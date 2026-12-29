"""
litex_sf2/openocd.py — OpenOCD JTAG Programmer & Libero eNVM Client Helper.

Provides three core utilities:
  1. `find_softconsole_openocd()` : Locates Microchip SoftConsole's bundled `openocd`
     binary (which includes the `microsemi-flashpro` JTAG driver and the
     `microsemi-smartfusion2-envm` flash driver at `0x60000000`).
  2. `generate_envm_cfg()`        : Converts a flat `.bin` (or `.hex`) image into
     Intel HEX and emits a Libero SoC `ENVM.cfg` Data Storage Client file.
  3. `run_openocd_download()`     : Executes JTAG operations without touching the
     500-cycle FPGA fabric flash array:
       - `target_mem="envm"`  : Programs eNVM at physical address `0x60000000`.
       - `target_mem="esram"` : Loads a `.bin` directly to `0x20000000` (eSRAM),
                                updates `VTOR`, `MSP`, and `PC`, and resumes!
       - `gdb_server=True`    : Starts a persistent OpenOCD GDB server on `:3333`.
"""
import os
import shutil
import subprocess
from pathlib import Path
from typing import Optional, Tuple


def find_softconsole_openocd(
    openocd_bin: str = "",
    openocd_scripts: str = "",
) -> Tuple[str, Optional[Path]]:
    """
    Auto-discover Microchip SoftConsole's OpenOCD executable and `scripts/` folder.

    Search order:
      1. Explicit `openocd_bin` / `openocd_scripts` arguments
      2. `OPENOCD_BIN` / `OPENOCD_SCRIPTS` / `SOFTCONSOLE_HOME` environment variables
      3. Standard Linux/Windows install roots (`/opt/microchip/SoftConsole*`, etc.)
      4. System `PATH` (`shutil.which("openocd")`)
    """
    exe = openocd_bin or os.environ.get("OPENOCD_BIN", "")
    scripts_env = openocd_scripts or os.environ.get("OPENOCD_SCRIPTS", "")

    search_roots = []
    sc_home = os.environ.get("SOFTCONSOLE_HOME", "")
    if sc_home:
        search_roots.append(Path(sc_home))

    for glob_base in (
        Path("/opt/microchip"),
        Path("/opt/microchip/SoftConsole"),
        Path("/opt/microsemi"),
        Path("C:/Microchip"),
        Path("C:/Microsemi"),
    ):
        if glob_base.exists():
            search_roots.extend(sorted(glob_base.glob("SoftConsole*"), reverse=True))

    if not exe:
        for root in search_roots:
            for rel in ("openocd/bin/openocd", "openocd/bin/openocd.exe"):
                cand = root / rel
                if cand.exists():
                    exe = str(cand)
                    break
            if exe:
                break

    if not exe:
        exe = shutil.which("openocd") or "openocd"

    scripts_dir: Optional[Path] = None
    if scripts_env and Path(scripts_env).exists():
        scripts_dir = Path(scripts_env).resolve()
    else:
        exe_path = Path(exe)
        if exe_path.exists():
            cand_scripts = exe_path.resolve().parents[1] / "share" / "openocd" / "scripts"
            if cand_scripts.exists():
                scripts_dir = cand_scripts
        if scripts_dir is None:
            for root in search_roots:
                cand_scripts = root / "openocd" / "share" / "openocd" / "scripts"
                if cand_scripts.exists():
                    scripts_dir = cand_scripts.resolve()
                    break

    return exe, scripts_dir


def generate_envm_cfg(
    firmware_image: Path,
    output_cfg: Path,
    client_name: str = "LITEX_BIOS",
    base_address: int = 0,
) -> Path:
    """
    Create a Libero SoC `ENVM.cfg` (`nvm_set_data_storage_client`) file from a
    compiled `.bin` or `.hex` firmware image.

    If `firmware_image` is a flat `.bin` (such as `software/bios/bios.bin`), this
    function invokes `arm-none-eabi-objcopy` to produce an Intel HEX file at relative
    offset `0x0000`, which Libero's eNVM configurator imports reliably across versions.
    """
    fw_path = Path(firmware_image).resolve()
    if not fw_path.exists():
        raise FileNotFoundError(f"Firmware image for ENVM.cfg not found: {fw_path}")

    output_cfg = Path(output_cfg).resolve()
    output_cfg.parent.mkdir(parents=True, exist_ok=True)

    if fw_path.suffix.lower() == ".bin":
        num_bytes = fw_path.stat().st_size
        hex_path = output_cfg.parent / f"{fw_path.stem}_envm.hex"
        objcopy = shutil.which("arm-none-eabi-objcopy") or "arm-none-eabi-objcopy"
        subprocess.run(
            [objcopy, "-I", "binary", "-O", "ihex", str(fw_path), str(hex_path)],
            check=True,
        )
        mem_file = hex_path.resolve()
    else:
        mem_file = fw_path
        sibling_bin = fw_path.with_suffix(".bin")
        if sibling_bin.exists():
            num_bytes = sibling_bin.stat().st_size
        else:
            num_bytes = 0
            for line in fw_path.read_text(encoding="utf-8", errors="ignore").splitlines():
                if line.startswith(":") and len(line) >= 11 and line[7:9] == "00":
                    num_bytes += int(line[1:3], 16)
            num_bytes = max(num_bytes, 16)

    cfg_lines = [
        "nvm_set_data_storage_client \\",
        f"   -client_name {{{client_name}}} \\",
        f"   -number_of_words {num_bytes} \\",
        "   -word_size 8 \\",
        "   -use_for_simulation {0} \\",
        "   -content_type {MEMORY_FILE} \\",
        "   -memory_file_format {INTELHEX} \\",
        f"   -memory_file {{{mem_file.as_posix()}}} \\",
        f"   -base_address {base_address} \\",
        "   -reprogram 1 \\",
        "   -use_as_rom 0 \\",
        "   -lock_address 0",
    ]
    output_cfg.write_text("\n".join(cfg_lines) + "\n", encoding="utf-8")
    return output_cfg


def run_openocd_download(
    image_path: str = "",
    die: str = "M2S025",
    target_mem: str = "envm",
    openocd_bin: str = "",
    openocd_scripts: str = "",
    flashpro_port: str = "",
    verify: bool = True,
    gdb_server: bool = False,
    gdb_port: int = 3333,
) -> None:
    """
    Perform direct JTAG eNVM programming, eSRAM RAM upload & boot, or GDB server
    startup via SoftConsole OpenOCD and the Creative Board's on-board FlashPro5.

    Args:
        image_path: Path to `.bin` image (required unless `gdb_server=True`).
        die: SmartFusion2 silicon die name (`M2S025` for Creative Board).
        target_mem: `"envm"` (writes to `0x60000000`) or `"esram"` (loads to `0x20000000`).
        openocd_bin: Optional explicit path to `openocd` binary.
        openocd_scripts: Optional explicit path to OpenOCD `scripts/` directory.
        flashpro_port: Optional FlashPro port identifier when multiple probes are connected.
        verify: Run `verify_image` readback verification after write/load.
        gdb_server: Launch persistent GDB server instead of one-shot download.
        gdb_port: TCP port for OpenOCD GDB server (default `3333`).
    """
    exe, scripts_dir = find_softconsole_openocd(openocd_bin, openocd_scripts)
    cmd = [exe]
    if scripts_dir is not None:
        cmd += ["-s", scripts_dir.as_posix()]

    cmd += ["-c", f"set DEVICE {die}"]
    if flashpro_port:
        cmd += ["-c", f"microsemi_flashpro port {flashpro_port}"]

    cmd += [
        "-f", "board/microsemi-cortex-m3.cfg",
        "-c", "proc sf2_mrw {a} { set v(0) 0; mem2array v 32 $a 1; return $v(0) }",
    ]

    # Mode 1: Persistent OpenOCD GDB Server
    if gdb_server:
        cmd += ["-c", f"gdb_port {gdb_port}"]
        print(f"[SF2-OpenOCD] Starting persistent GDB server on TCP port {gdb_port} ({die})...")
        print(f"[SF2-OpenOCD] Command: {' '.join(cmd)}")
        subprocess.run(cmd, check=True)
        return

    img_file = Path(image_path).resolve()
    if not img_file.exists():
        raise FileNotFoundError(f"Binary image not found for OpenOCD download: {img_file}")
    target_posix = img_file.as_posix()

    # Mode 2: Direct volatile upload & execution in eSRAM (0x20000000) — zero flash wear
    if target_mem == "esram":
        cmd += [
            "-c", "init",
            "-c", f"{die}.cpu configure -work-area-phys 0x2000F000 -work-area-size 0x1000",
            "-c", "reset halt",
            "-c", f"load_image {{{target_posix}}} 0x20000000 bin",
        ]
        if verify:
            cmd += ["-c", f"verify_image {{{target_posix}}} 0x20000000 bin"]
        cmd += [
            "-c", "mww 0xE000ED08 0x20000000",          # SCB->VTOR = 0x20000000
            "-c", "reg sp [sf2_mrw 0x20000000]",         # Load initial MSP from vector[0]
            "-c", "reg pc [sf2_mrw 0x20000004]",         # Load Reset_Handler from vector[1]
            "-c", "resume",
            "-c", "shutdown",
        ]
        print(f"[SF2-OpenOCD] Uploading & booting {target_posix} directly in eSRAM (0x20000000)...")

    # Mode 3: Non-volatile eNVM flash programming (0x60000000) — zero FPGA fabric wear
    else:
        cmd += [
            "-c", "init",
            "-c", "reset init",
            # Set eNVM wait-states in SYSREG->ENVM_CR (0x4003800C) for reliable JTAG programming
            "-c", "mww 0x4003800c [expr {([sf2_mrw 0x4003800c] & 0xffffe01f) | 0x00001fe0}]",
            "-c", f"flash write_image {{{target_posix}}} 0x60000000 bin",
        ]
        if verify:
            cmd += ["-c", f"verify_image {{{target_posix}}} 0x60000000 bin"]
        cmd += [
            "-c", "reset run",
            "-c", "shutdown",
        ]
        print(f"[SF2-OpenOCD] Programming {target_posix} to SmartFusion2 eNVM (0x60000000)...")

    print(f"[SF2-OpenOCD] Command: {' '.join(cmd)}")
    subprocess.run(cmd, check=True)
