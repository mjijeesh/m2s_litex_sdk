"""
litex_sf2 — SmartFusion2 Hard Cortex-M3 + LiteX Soft Peripherals SDK (v1.00).

Exposes the core SoC integration classes and build/deployment helpers used by
board targets (starting with the Future Electronics SmartFusion2 Creative Board).
"""

__version__ = "1.0.1"

from litex_sf2.cpu.smartfusion2_m3.mss_config import MSSMinimalConfig
from litex_sf2.openocd import (
    find_softconsole_openocd,
    generate_envm_cfg,
    run_openocd_download,
)
from litex_sf2.soc_sf2 import (
    SmartFusion2SoC,
    clean_dedicated_pdc_pins,
    execute_target_build,
    run_libero_flow,
)

__all__ = [
    "__version__",
    "MSSMinimalConfig",
    "SmartFusion2SoC",
    "clean_dedicated_pdc_pins",
    "execute_target_build",
    "find_softconsole_openocd",
    "generate_envm_cfg",
    "run_libero_flow",
    "run_openocd_download",
]
