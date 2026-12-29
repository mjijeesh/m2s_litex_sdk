"""
litex_sf2/cpu/smartfusion2_m3/mss_config.py — Bare-Minimum MSS & Clock/Reset Tcl Generator.

This module generates deterministic Libero SoC 2025.2 Tcl procedures that instantiate:
  1. `sf2_clk_rst` : A scalar-port SmartDesign containing:
       - `FAB_CCC_0`    (FCCC PLL locking onto the 50 MHz board crystal on `CLK0_PAD`)
       - `FABOSC_0`     (On-chip 50 MHz RC oscillator required by `CoreResetP`)
       - `SYSRESET_POR` (Dedicated `DEVRST_N` silicon power-on-reset macro)
       - `CORERESETP_0` (Microchip reset sequencer coordinating PLL lock & MSS readiness)
  2. `m3_sys_MSS`  : A bare `Actel:SmartFusion2MSS:MSS:1.1.500` component with:
       - Hard ARM Cortex-M3 (`CM3`), 256 KB `eNVM`, and 64 KB `eSRAM`
       - `FIC32_0` 32-bit AHB-Lite Master enabled (`0x30000000` & `0x50000000` fabric apertures)
       - `MSS_INT_F2M[15:0]` fabric-to-MSS interrupt controller inputs enabled
       - ALL hard MSS peripherals (`MMUART_0/1`, `SPI_0/1`, `I2C_0/1`, `CAN`, `GPIO`,
         `MAC`, `MDDR`, `USB`, `RTC`, `WATCHDOG`, `DMA`) explicitly disabled so LiteX
         soft IP handles all board I/O with deterministic fabric clocking.

Clock-Tree Architecture (Critical Hardware Detail):
  Inside `m3_sys_MSS`, SmartFusion2's internal `MSS_CCC` requires its input reference
  pin (`MCCC_CLK_BASE`) to match the lowest enabled MSS/FIC clock frequency (`FIC_0_CLK`,
  e.g. 50 MHz), and uses an internal multiplier to run the Cortex-M3 at `mss_clk_mhz`
  (e.g. 100 MHz, `FIC32_0_DIVISOR = 2`). Accordingly, `FAB_CCC_0` drives a single
  phase-aligned 50 MHz global clock (`GL0`) to `MCCC_CLK_BASE`, `CORERESETP_0:CLK_BASE`,
  and `FIC_0_CLK` (LiteX `cd_sys.clk`).
"""
from dataclasses import asdict, dataclass
import json
from pathlib import Path
from typing import Dict


@dataclass
class MSSMinimalConfig:
    """
    Configuration dataclass holding clock, memory, and eNVM parameters for the
    SmartFusion2 Hard Cortex-M3 + FIC_0 subsystem.
    """
    board_name: str = "m2s_creative"
    device: str = "M2S025-1VF256"
    libero_pa4_die: str = "PA4M2500_N"
    die: str = "M2S025"
    package: str = "vf256"

    # On-chip non-volatile and volatile memory capacities for M2S025
    envm_kb: int = 256
    esram_kb: int = 64

    # Clock frequencies in MHz
    board_clk_mhz: float = 50.0   # External crystal feeding hardwired CLK0_PAD (H16)
    mss_clk_mhz: float = 100.0    # Hard ARM Cortex-M3 core clock (M3_CLK)
    fic0_clk_mhz: float = 50.0    # LiteX fabric sys_clk & FIC_0 synchronous bridge clock

    # Boot & eNVM options
    envm_remap_base: str = "0x00000000"
    envm_cfg_file: str = ""
    cache_enabled: bool = False

    def validate(self) -> None:
        """
        Validate clock ratios before emitting Verilog or Libero Tcl.

        Raises:
            ValueError: If `mss_clk_mhz` is lower than `fic0_clk_mhz` or is not an
                        integer multiple of `fic0_clk_mhz` (required by `FIC32_0_DIVISOR`).
        """
        if self.board_clk_mhz <= 0 or self.fic0_clk_mhz <= 0 or self.mss_clk_mhz <= 0:
            raise ValueError("All clock frequencies (board, mss, fic0) must be positive.")

        if self.mss_clk_mhz < self.fic0_clk_mhz:
            raise ValueError(
                f"mss_clk_mhz ({self.mss_clk_mhz} MHz) must be >= fic0_clk_mhz ({self.fic0_clk_mhz} MHz)."
            )

        ratio = self.mss_clk_mhz / self.fic0_clk_mhz
        if abs(ratio - round(ratio)) > 1e-3:
            raise ValueError(
                f"mss_clk_mhz ({self.mss_clk_mhz} MHz) must be an integer multiple of "
                f"fic0_clk_mhz ({self.fic0_clk_mhz} MHz)."
            )

    def to_tcl(
        self,
        clk_sd_name: str = "sf2_clk_rst",
        mss_component_name: str = "m3_sys_MSS",
    ) -> str:
        """
        Render the complete Libero SoC 2025.2 Tcl script defining `litex_create_clk_rst`
        and `litex_create_mss`.

        Args:
            clk_sd_name: Name of the Clock & Reset SmartDesign module.
            mss_component_name: Name of the SmartFusion2 MSS IP component.

        Returns:
            Complete Tcl script text ready to be sourced by `libero/build_libero_project.tcl`.
        """
        self.validate()
        in_mhz = int(round(self.board_clk_mhz))
        fclk_int = int(round(self.mss_clk_mhz))
        fic0_int = int(round(self.fic0_clk_mhz))
        fic0_div = max(1, int(round(self.mss_clk_mhz / self.fic0_clk_mhz)))

        lines = [
            "# ============================================================================",
            "# Auto-Generated SmartFusion2 Minimal Cortex-M3 + FIC_0 Configuration (v1.00)",
            f"# Board  : {self.board_name}",
            f"# Device : {self.device} (Die: {self.die} / Libero PA4: {self.libero_pa4_die})",
            f"# Clocks : CLK0_PAD={in_mhz} MHz | M3_CLK={fclk_int} MHz | FIC_0/sys_clk={fic0_int} MHz",
            "# ============================================================================",
            f'set LITEX_BOARD_NAME "{self.board_name}"',
            f'set LITEX_DEVICE "{self.device}"',
            f'set LITEX_DIE "{self.die}"',
            f'set LITEX_PA4_DIE "{self.libero_pa4_die}"',
            f'set LITEX_PACKAGE "{self.package}"',
            f"set LITEX_BOARD_CLK_MHZ {in_mhz}",
            f"set LITEX_M3_CLK_MHZ {fclk_int}",
            f"set LITEX_FIC0_CLK_MHZ {fic0_int}",
            f"set LITEX_ENVM_KB {self.envm_kb}",
            f'set LITEX_ENVM_CFG "{self.envm_cfg_file}"',
            "",
            "# ----------------------------------------------------------------------------",
            "# Procedure 1: litex_create_clk_rst",
            "# Builds the scalar-only Clock & Reset SmartDesign:",
            "#   - FAB_CCC_0    : PLL locks to 50 MHz CLK0_PAD (H16) and outputs a single",
            "#                    50 MHz GL0 feeding MCCC_CLK_BASE, CoreResetP, and FIC_0_CLK.",
            "#   - CORERESETP_0 : Coordinates power-on reset release (MSS_READY / INIT_DONE).",
            "#   - FABOSC_0     : Internal 25/50 MHz RC oscillator driving CoreResetP state machine.",
            "#   - SYSRESET_POR : Connects dedicated DEVRST_N pad (SW1) to CoreResetP.",
            "# ----------------------------------------------------------------------------",
            f'proc litex_create_clk_rst {{ {{sd_name "{clk_sd_name}"}} }} {{',
            "    global LITEX_BOARD_CLK_MHZ LITEX_FIC0_CLK_MHZ",
            "",
            "    # 1A. Configure Fabric CCC PLL (GL0 = FIC_0_CLK_MHZ = MCCC_CLK_BASE)",
            "    create_and_configure_core -core_vlnv {Actel:SgCore:FCCC:2.0.201} -component_name {FAB_CCC_0} -params [list \\",
            '        "CLK0_IS_USED:false" \\',
            '        "CLK0_PAD_IS_USED:true" \\',
            '        "GL0_IN_0_SRC:PLL" \\',
            '        "GL0_IS_USED:true" \\',
            '        "GL0_OUT_0_FREQ:${LITEX_FIC0_CLK_MHZ}" \\',
            '        "GL1_IS_USED:false" \\',
            '        "PLL_IN_FREQ:${LITEX_BOARD_CLK_MHZ}" \\',
            '        "PLL_IN_SRC:IO_HARDWIRED_0" \\',
            '        "PLL_IS_USED:true" ]',
            "",
            "    # 1B. Create SmartDesign container and declare scalar top-level ports",
            "    create_smartdesign -sd_name ${sd_name}",
            "    auto_promote_pad_pins -promote_all 0",
            "",
            "    sd_create_scalar_port -sd_name ${sd_name} -port_name {CLK0_PAD}             -port_direction {IN}  -port_is_pad {1}",
            "    sd_create_scalar_port -sd_name ${sd_name} -port_name {DEVRST_N}             -port_direction {IN}  -port_is_pad {1}",
            "    sd_create_scalar_port -sd_name ${sd_name} -port_name {FAB_RESET_N}          -port_direction {IN}",
            "    sd_create_scalar_port -sd_name ${sd_name} -port_name {MSS_RESET_N_M2F}      -port_direction {IN}",
            "    sd_create_scalar_port -sd_name ${sd_name} -port_name {MCCC_CLK_BASE}        -port_direction {OUT}",
            "    sd_create_scalar_port -sd_name ${sd_name} -port_name {FIC_0_CLK}            -port_direction {OUT}",
            "    sd_create_scalar_port -sd_name ${sd_name} -port_name {PLL_LOCK}             -port_direction {OUT}",
            "    sd_create_scalar_port -sd_name ${sd_name} -port_name {MSS_RESET_N_F2M}      -port_direction {OUT}",
            "    sd_create_scalar_port -sd_name ${sd_name} -port_name {FIC_2_APB_M_PRESET_N} -port_direction {IN}",
            "    sd_create_scalar_port -sd_name ${sd_name} -port_name {MSS_READY}            -port_direction {OUT}",
            "    sd_create_scalar_port -sd_name ${sd_name} -port_name {INIT_DONE}            -port_direction {OUT}",
            "    sd_create_scalar_port -sd_name ${sd_name} -port_name {POWER_ON_RESET_N}     -port_direction {OUT}",
            "",
            "    # 1C. Instantiate FCCC, CoreResetP, RC Oscillator, and SYSRESET macro",
            "    sd_instantiate_component -sd_name ${sd_name} -component_name {FAB_CCC_0} -instance_name {CCC_0}",
            "",
            "    sd_instantiate_core -sd_name ${sd_name} -core_vlnv {Actel:DirectCore:CoreResetP:7.1.100} -instance_name {CORERESETP_0}",
            "    sd_configure_core_instance -sd_name ${sd_name} -instance_name {CORERESETP_0} -params [list \\",
            '        "DDR_WAIT:200" \\',
            '        "DEVICE_090:0" \\',
            '        "DEVICE_VOLTAGE:2" \\',
            '        "ENABLE_SOFT_RESETS:false" \\',
            '        "EXT_RESET_CFG:0" \\',
            '        "FDDR_IN_USE:false" \\',
            '        "MDDR_IN_USE:false" \\',
            '        "SDIF0_IN_USE:false" \\',
            '        "SDIF0_PCIE:false" \\',
            '        "SDIF0_PCIE_HOTRESET:true" \\',
            '        "SDIF0_PCIE_L2P2:true" \\',
            '        "SDIF1_IN_USE:false" \\',
            '        "SDIF1_PCIE:false" \\',
            '        "SDIF1_PCIE_HOTRESET:true" \\',
            '        "SDIF1_PCIE_L2P2:true" \\',
            '        "SDIF2_IN_USE:false" \\',
            '        "SDIF2_PCIE:false" \\',
            '        "SDIF2_PCIE_HOTRESET:true" \\',
            '        "SDIF2_PCIE_L2P2:true" \\',
            '        "SDIF3_IN_USE:false" \\',
            '        "SDIF3_PCIE:false" \\',
            '        "SDIF3_PCIE_HOTRESET:true" \\',
            '        "SDIF3_PCIE_L2P2:true" ] -validate_rules 0',
            "    sd_save_core_instance_config -sd_name ${sd_name} -instance_name {CORERESETP_0}",
            "    sd_mark_pins_unused -sd_name ${sd_name} -pin_names {CORERESETP_0:M3_RESET_N}",
            "    sd_connect_pins_to_constant -sd_name ${sd_name} -pin_names {CORERESETP_0:CONFIG1_DONE} -value {VCC}",
            "    sd_connect_pins_to_constant -sd_name ${sd_name} -pin_names {CORERESETP_0:CONFIG2_DONE} -value {VCC}",
            "",
            "    sd_instantiate_core -sd_name ${sd_name} -core_vlnv {Actel:SgCore:OSC:2.0.101} -instance_name {FABOSC_0}",
            "    sd_configure_core_instance -sd_name ${sd_name} -instance_name {FABOSC_0} -params { \\",
            '        "FAMILY:19" \\',
            '        "PARAM_IS_FALSE:false" \\',
            '        "RCOSC_1MHZ_DRIVES_CCC:0" \\',
            '        "RCOSC_1MHZ_DRIVES_FAB:0" \\',
            '        "RCOSC_1MHZ_IS_USED:0" \\',
            '        "RCOSC_25_50MHZ_DRIVES_CCC:0" \\',
            '        "RCOSC_25_50MHZ_DRIVES_FAB:1" \\',
            '        "RCOSC_25_50MHZ_IS_USED:1" \\',
            '        "VOLTAGE_IS_1_2:true" \\',
            '        "XTLOSC_DRIVES_CCC:0" \\',
            '        "XTLOSC_DRIVES_FAB:0" \\',
            '        "XTLOSC_FREQ:0.0" \\',
            '        "XTLOSC_IS_USED:0" \\',
            '        "XTLOSC_SRC:CRYSTAL" } -validate_rules 0',
            "    sd_save_core_instance_config -sd_name ${sd_name} -instance_name {FABOSC_0}",
            "",
            "    sd_instantiate_macro -sd_name ${sd_name} -macro_name {SYSRESET} -instance_name {SYSRESET_POR}",
            "",
            "    # 1D. Connect clock and reset nets (single GL0 global clock -> zero phase skew)",
            '    sd_connect_pins -sd_name ${sd_name} -pin_names {"CCC_0:CLK0_PAD" "CLK0_PAD"}',
            '    sd_connect_pins -sd_name ${sd_name} -pin_names {"CCC_0:GL0" "CORERESETP_0:CLK_BASE" "MCCC_CLK_BASE" "FIC_0_CLK"}',
            '    sd_connect_pins -sd_name ${sd_name} -pin_names {"CCC_0:LOCK" "PLL_LOCK"}',
            '    sd_connect_pins -sd_name ${sd_name} -pin_names {"DEVRST_N" "SYSRESET_POR:DEVRST_N"}',
            '    sd_connect_pins -sd_name ${sd_name} -pin_names {"CORERESETP_0:POWER_ON_RESET_N" "POWER_ON_RESET_N" "SYSRESET_POR:POWER_ON_RESET_N"}',
            '    sd_connect_pins -sd_name ${sd_name} -pin_names {"CORERESETP_0:RCOSC_25_50MHZ" "FABOSC_0:RCOSC_25_50MHZ_O2F"}',
            '    sd_connect_pins -sd_name ${sd_name} -pin_names {"CORERESETP_0:FAB_RESET_N" "FAB_RESET_N"}',
            '    sd_connect_pins -sd_name ${sd_name} -pin_names {"CORERESETP_0:RESET_N_M2F" "MSS_RESET_N_M2F"}',
            '    sd_connect_pins -sd_name ${sd_name} -pin_names {"CORERESETP_0:RESET_N_F2M" "MSS_RESET_N_F2M"}',
            '    sd_connect_pins -sd_name ${sd_name} -pin_names {"CORERESETP_0:FIC_2_APB_M_PRESET_N" "FIC_2_APB_M_PRESET_N"}',
            '    sd_connect_pins -sd_name ${sd_name} -pin_names {"CORERESETP_0:MSS_HPMS_READY" "MSS_READY"}',
            '    sd_connect_pins -sd_name ${sd_name} -pin_names {"CORERESETP_0:INIT_DONE" "INIT_DONE"}',
            "",
            "    auto_promote_pad_pins -promote_all 1",
            "    save_smartdesign -sd_name ${sd_name}",
            "    generate_component -component_name ${sd_name}",
            "}",
            "",
            "# ----------------------------------------------------------------------------",
            "# Procedure 2: litex_create_mss",
            "# Configures the bare Hard Cortex-M3 MSS component:",
            "#   - MSS_CCC : Multiplies 50 MHz CLK_BASE -> 100 MHz M3_CLK; divides FIC32_0",
            "#               back to 50 MHz so FIC_0 runs 1:1 with LiteX sys_clk.",
            "#   - FIC32_0 : 32-bit AHB-Lite Master enabled (Regions 0 & 1).",
            "#   - INTR    : Fabric-to-MSS interrupts MSS_INT_F2M[15:0] enabled.",
            "#   - SWITCH  : Remaps 256 KB eNVM to Cortex-M3 boot address 0x00000000.",
            "#   - ALL hard MSS peripherals disabled (LiteX soft peripherals used instead).",
            "# ----------------------------------------------------------------------------",
            f'proc litex_create_mss {{ {{mss_name "{mss_component_name}"}} {{envm_cfg ""}} }} {{',
            "    create_and_configure_core -core_vlnv {Actel:SmartFusion2MSS:MSS:1.1.500} -component_name ${mss_name} -params {}",
            "",
            "    # 2A. Instruction Cache Controller",
            "    mss_configure_instance -component_name ${mss_name} -instance_name {CC} -params [list \\",
            f'        "CACHE_ENABLED:{str(self.cache_enabled).lower()}" \\',
            '        "CC_CACHE_REGION:128MB_0001" ]',
            "    mss_save_instance_config -component_name ${mss_name} -instance_name {CC}",
            "",
            "    # 2B. MSS Internal Clock Conditioning Circuit (REFCLK_FREQ = FIC0_CLK_MHZ)",
            "    mss_configure_instance -component_name ${mss_name} -instance_name {CCC} -params [list \\",
            '        "FAB_PLL_LOCK_EN:false" \\',
            '        "FAB_PLL_LOCK_IS_USED:1" \\',
            '        "FAB_PLL_LOCK_LOST_EN:false" \\',
            '        "FACC_GLMUX_SEL_IS_USED:false" \\',
            f'        "FCLK_FREQ:{fclk_int}" \\',
            '        "FCLK_PCLK0_DIVISOR:1" \\',
            '        "FCLK_PCLK1_DIVISOR:1" \\',
            f'        "FIC32_0_DIVISOR:{fic0_div}" \\',
            '        "FIC32_1_DIVISOR:1" \\',
            '        "MDDR_CLK_FIC64_DIVISOR:1" \\',
            '        "MDDR_FCLK_MULT:1" \\',
            '        "MPLL_LOCK_COUNT:32" \\',
            '        "MPLL_LOCK_EN:false" \\',
            '        "MPLL_LOCK_IS_USED:false" \\',
            '        "MPLL_LOCK_LOST_EN:false" \\',
            '        "MPLL_LOCK_WINDOW:8000" \\',
            '        "MPLL_SUPPLY_VOLTAGE:3_3" \\',
            f'        "REFCLK_FREQ:{self.fic0_clk_mhz:.2f}" \\',
            '        "REFCLK_SRC:CLK_BASE" ]',
            "    mss_save_instance_config -component_name ${mss_name} -instance_name {CCC}",
            "",
            "    # 2C. Fabric / Peripherals Configuration Master",
            "    mss_configure_instance -component_name ${mss_name} -instance_name {CFGM} -params {\\",
            '        "CFG_FABRIC:1" \\',
            '        "CFG_MDDR:0" \\',
            '        "MASTER:MSS" \\',
            '        "MDDR_CONFIG_LOCAL:1" \\',
            '        "PER2_PADDR_MSB:15" }',
            "    mss_save_instance_config -component_name ${mss_name} -instance_name {CFGM}",
            "",
            "    # 2D. Hard ARM Cortex-M3 Core",
            "    mss_configure_instance -component_name ${mss_name} -instance_name {CM3} -params {\\",
            '        "MPU_USED:true" \\',
            '        "RX_EV_USED:false" \\',
            '        "SLEEPDEEP_USED:false" \\',
            '        "SLEEPHOLD_USED:false" \\',
            '        "SLEEPING_USED:false" \\',
            '        "STCALIB:0x2000000" \\',
            '        "STCLK_DIVISOR:STCLK_DIVISOR_32" \\',
            '        "TRACE_USED:false" \\',
            '        "TRACECLK_DIV2_SEL:false" \\',
            '        "TX_EV_USED:false" }',
            "    mss_save_instance_config -component_name ${mss_name} -instance_name {CM3}",
            "",
            "    # 2E. FIC_0 32-bit AHB-Lite Master Interface -> LiteX Wishbone/CSR Interconnect",
            "    mss_enable_instance -component_name ${mss_name} -instance_name {FIC32_0}",
            "    mss_configure_instance -component_name ${mss_name} -instance_name {FIC32_0} -params [list \\",
            '        "EXPOSE_MASTER_IDENTITY:false" \\',
            f'        "FAB_CLK_FREQUENCY:{self.fic0_clk_mhz:.3f}" \\',
            '        "INTERFACE_MASTER:1" \\',
            '        "INTERFACE_SLAVE:false" \\',
            '        "INTERFACE_TYPE:INTERFACE_AHB" \\',
            f'        "MSS_CLK_FREQUENCY:{self.mss_clk_mhz:.3f}" \\',
            '        "USE_BYPASS_MODE:false" \\',
            '        "USE_FAB_REGION_0:true" \\',
            '        "USE_FAB_REGION_1:true" \\',
            '        "USE_FAB_REGION_2:false" \\',
            '        "USE_FAB_REGION_3:false" \\',
            '        "USE_FAB_REGION_4:false" \\',
            '        "USE_FAB_REGION_5:false" ]',
            "    mss_save_instance_config -component_name ${mss_name} -instance_name {FIC32_0}",
            "",
            "    # 2F. Fabric-to-MSS Interrupts (MSS_INT_F2M[15:0]) & Reset Controller",
            "    mss_configure_instance -component_name ${mss_name} -instance_name {INTR} -params {\\",
            '        "CC_INTERRUPT_EN:0x7" \\',
            '        "DDRB_INTERRUPT_EN:0x3FF" \\',
            '        "F2H_INTERRUPT_USED:true" \\',
            '        "H2F_INTERRUPT_USED:false" \\',
            '        "SW_INTERRUPT_EN:0x7F" }',
            "    mss_save_instance_config -component_name ${mss_name} -instance_name {INTR}",
            "",
            "    mss_configure_instance -component_name ${mss_name} -instance_name {RESET} -params {\\",
            '        "FAB_M3_RESET_N_USED:false" \\',
            '        "FPGA_RESET_N_USED:true" \\',
            '        "USER_MSS_RESET_N_USED:true" }',
            "    mss_save_instance_config -component_name ${mss_name} -instance_name {RESET}",
            "",
            "    # 2G. Disable every hard MSS peripheral (UART/SPI/I2C/GPIO/etc. live in LiteX fabric)",
            "    foreach periph {MMUART_0 MMUART_1 SPI_0 SPI_1 I2C_0 I2C_1 CAN GPIO MAC MDDR USB RTC WATCHDOG DMA} {",
            "        mss_disable_instance -component_name ${mss_name} -instance_name ${periph}",
            "    }",
            "",
            "    # 2H. AHB Bus Matrix Switch: Map eNVM (256 KB) to Cortex-M3 boot address 0x00000000",
            "    mss_configure_instance -component_name ${mss_name} -instance_name {SWITCH} -params [list \\",
            '        "CORTEXM3_REMAP:ENVM" \\',
            f'        "ENVM_REMAP_BASE_ADDRESS:{self.envm_remap_base}" \\',
            '        "ENVM_REMAP_FABRIC_BASE_ADDRESS:0x00000000" \\',
            '        "ENVM_REMAP_FABRIC_IS_USED:false" \\',
            f'        "ENVM_REMAP_REGION_SIZE:{self.envm_kb}" \\',
            '        "ESRAM_MAX_LAT_SW_MAX_LATENCY_ESRAM0:8" \\',
            '        "ESRAM_MAX_LAT_SW_MAX_LATENCY_ESRAM1:8" ]',
            "    mss_save_instance_config -component_name ${mss_name} -instance_name {SWITCH}",
            "",
            "    # 2I. Optional eNVM Data Storage Client (embeds LiteX bios.bin or custom hex)",
            "    #     When envm_cfg is empty (--no-embed-bios), eNVM is omitted from the",
            "    #     generated bitstream so Libero programs ONLY the FPGA fabric.",
            '    if { $envm_cfg ne "" && [file exists $envm_cfg] } {',
            '        puts "INFO: Configuring eNVM initialization client from: $envm_cfg"',
            "        mss_configure_envm -component_name ${mss_name} -cfg_file $envm_cfg",
            "    } else {",
            '        puts "INFO: No eNVM client configured — bitstream will program FPGA Fabric ONLY."',
            "    }",
            "",
            "    generate_component -component_name ${mss_name}",
            "}",
        ]
        return "\n".join(lines) + "\n"

    def save(self, build_dir: Path) -> Dict[str, Path]:
        """
        Persist both `litex_mss_config.tcl` (sourced by Libero) and
        `litex_mss_config.json` (human-readable audit artifact) into `build_dir`.
        """
        build_dir.mkdir(parents=True, exist_ok=True)
        tcl_file = build_dir / "litex_mss_config.tcl"
        json_file = build_dir / "litex_mss_config.json"
        tcl_file.write_text(self.to_tcl(), encoding="utf-8")
        json_file.write_text(json.dumps(asdict(self), indent=2), encoding="utf-8")
        return {"tcl": tcl_file, "json": json_file}
