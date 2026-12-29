"""
litex_sf2.cpu.smartfusion2_m3 — Hard ARM Cortex-M3 MSS wrapper for LiteX.

Contains:
  - SmartFusion2M3   : LiteX CPU class bridging FIC_0 AHB-Lite -> Wishbone CSRs
  - MSSMinimalConfig : Libero 2025.2 Tcl generator for bare-minimum PLL/Reset + M3
  - C/ASM runtime    : crt0.S, boot-helper.S, system.h, and irq.h used by LiteX BIOS
"""
from litex_sf2.cpu.smartfusion2_m3.mss_config import MSSMinimalConfig

try:
    from litex_sf2.cpu.smartfusion2_m3.core import SmartFusion2M3
except ImportError:
    SmartFusion2M3 = None

__all__ = ["SmartFusion2M3", "MSSMinimalConfig"]
