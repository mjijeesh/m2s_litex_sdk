# ==============================================================================
# File    : libero/build_libero_project.tcl
# Version : 1.01
# Purpose : Modular Libero SoC 2025.2 batch Tcl flow for SmartFusion2 + LiteX.
#
# Usage from shell (or invoked automatically by `targets/future_m2s_creative.py`):
#   libero SCRIPT:libero/build_libero_project.tcl \
#       "SCRIPT_ARGS:<litex_build_dir> <device_part> <mode> <CLEAN|KEEP> ?<envm_cfg|NONE>?"
#
# Supported <mode> values:
#   - CREATE          : Create Libero project, generate sf2_clk_rst + m3_sys_MSS,
#                       import LiteX Verilog, PDC, derived SDC & optional eth_rmii.sdc.
#   - SYNTHESIZE      : Run Synplify Pro synthesis.
#   - PLACE_AND_ROUTE : Run synthesis and timing-driven layout Place-and-Route.
#   - VERIFY_TIMING   : Run synthesis, P&R, and static timing verification.
#   - BITFILE         : Build `.ppd` bitstream (Fabric + eNVM, or Fabric-only if NONE).
#   - UPDATE_ENVM     : Refresh ONLY the eNVM client inside an existing routed project,
#                       regenerate `.ppd`, and program via FlashPro (skips synth & P&R!).
#   - PROGRAM         : Program an existing `.ppd` bitstream via FlashPro5 JTAG.
#   - ALL             : Full synthesis -> P&R -> timing -> bitstream -> FlashPro program.
# ==============================================================================

# ------------------------------------------------------------------------------
# Section 1: Parse & Normalize Command-Line Arguments
# ------------------------------------------------------------------------------
if { $argc < 1 } {
    puts "ERROR: Expected SCRIPT_ARGS:<litex_build_dir> ?<device_part>? ?<mode>? ?CLEAN|KEEP? ?<envm_cfg|NONE>?"
    exit 1
}

set LITEX_BUILD_DIR [file normalize [lindex $argv 0]]
set DEVICE_PART     [expr { $argc >= 2 ? [lindex $argv 1] : "M2S025-1VF256" }]
set RUN_MODE        [string toupper [expr { $argc >= 3 ? [lindex $argv 2] : "CREATE" }]]
set CLEAN_FLAG      [string toupper [expr { $argc >= 4 ? [lindex $argv 3] : "CLEAN" }]]
set ENVM_CFG_ARG    [expr { $argc >= 5 ? [lindex $argv 4] : "" }]

# Convenient mode aliases
if {$RUN_MODE eq "PNR"}    { set RUN_MODE "PLACE_AND_ROUTE" }
if {$RUN_MODE eq "TIMING"} { set RUN_MODE "VERIFY_TIMING" }

set GATEWARE_DIR [file join $LITEX_BUILD_DIR "gateware"]
set LIBERO_PRJ   [file join $LITEX_BUILD_DIR "libero_prj"]
set PRJ_NAME     "litex_sf2_soc"
set PRJX_FILE    [file join $LIBERO_PRJ "${PRJ_NAME}.prjx"]

# ------------------------------------------------------------------------------
# Section 2: Load Auto-Generated MSS & Clock/Reset Configuration Procedures
# ------------------------------------------------------------------------------
set MSS_TCL_FILE [file join $GATEWARE_DIR "litex_mss_config.tcl"]
if { ![file exists $MSS_TCL_FILE] } {
    puts "ERROR: Missing $MSS_TCL_FILE — run target script without --skip-litex-build first."
    exit 1
}
source $MSS_TCL_FILE

# Allow CLI override of eNVM configuration:
#   - "NONE"   -> Explicitly disable eNVM client (FPGA Fabric-ONLY bitstream)
#   - "<path>" -> Explicit ENVM.cfg file path
if { [string toupper $ENVM_CFG_ARG] eq "NONE" } {
    set LITEX_ENVM_CFG ""
    set DISABLE_ENVM_CLIENT 1
} else {
    set DISABLE_ENVM_CLIENT 0
    if { $ENVM_CFG_ARG ne "" } {
        set LITEX_ENVM_CFG [file normalize $ENVM_CFG_ARG]
    }
}

# ------------------------------------------------------------------------------
# Section 3: Helper Procedures (Constraints, Tool Runner, and eNVM Refresh)
# ------------------------------------------------------------------------------

# Associate SDC / PDC constraint files with a specific Libero tool (SYNTHESIZE,
# PLACEROUTE, or VERIFYTIMING), handling both `top::work` and `top` root naming.
proc set_tool_constraints {tool module_root module_short file_list} {
    if {[llength $file_list] == 0} {
        return
    }
    puts "INFO: Associating constraints with $tool: $file_list"
    set cmd [list organize_tool_files -tool $tool]
    foreach f $file_list {
        lappend cmd -file $f
    }
    lappend cmd -module $module_root -input_type {constraint}
    if {[catch { eval $cmd }]} {
        set cmd2 [list organize_tool_files -tool $tool]
        foreach f $file_list {
            lappend cmd2 -file $f
        }
        lappend cmd2 -module $module_short -input_type {constraint}
        if {[catch { eval $cmd2 } err2]} {
            puts "WARNING: Constraint association note for $tool: $err2"
        }
    }
}

# Configure optional parameters (single string or Tcl list of `KEY:VALUE` entries)
# on a Libero tool stage and execute `run_tool`.
proc run_stage {tool_name {params ""}} {
    puts "INFO: === Running Libero Stage: $tool_name ==="
    if {[llength $params] > 0} {
        set cfg_cmd [list configure_tool -name $tool_name]
        foreach p $params {
            lappend cfg_cmd -params $p
        }
        if {[catch { eval $cfg_cmd } cfg_err]} {
            puts "WARNING: configure_tool($tool_name) note: $cfg_err"
        }
    }
    run_tool -name $tool_name
}

# Resolve active ENVM.cfg path (returns "" when FPGA-only mode is active).
proc resolve_envm_cfg {} {
    global LITEX_ENVM_CFG GATEWARE_DIR DISABLE_ENVM_CLIENT
    if { $DISABLE_ENVM_CLIENT } {
        return ""
    }
    set cfg $LITEX_ENVM_CFG
    if {$cfg eq "" && [file exists [file join $GATEWARE_DIR "ENVM.cfg"]]} {
        set cfg [file normalize [file join $GATEWARE_DIR "ENVM.cfg"]]
    }
    return $cfg
}

# Refresh `m3_sys_MSS` with a new eNVM Data Storage Client (`ENVM.cfg`) without
# recreating the rest of the project (used by `BITFILE`, `UPDATE_ENVM`, and `ALL`).
proc refresh_mss_with_envm {} {
    global DISABLE_ENVM_CLIENT
    set cfg [resolve_envm_cfg]
    if { $DISABLE_ENVM_CLIENT } {
        puts "INFO: FPGA-only bitstream requested; skipping eNVM client refresh."
        return
    }
    if {$cfg ne "" && [file exists $cfg]} {
        puts "INFO: Updating eNVM client on m3_sys_MSS from: $cfg"
        if {[catch {
            open_mss_component -component_name {m3_sys_MSS}
            mss_configure_envm -component_name {m3_sys_MSS} -cfg_file $cfg
            generate_component -component_name {m3_sys_MSS}
            catch { close_mss_component -component_name {m3_sys_MSS} }
        } err]} {
            puts "INFO: Re-generating m3_sys_MSS component with updated eNVM config ($err)..."
            catch { delete_component -component_name {m3_sys_MSS} }
            litex_create_mss "m3_sys_MSS" $cfg
            build_design_hierarchy
        }
    }
}

# Generate FPGA/eNVM programming data and export the `.ppd` bitstream file.
proc generate_programming_artifacts {} {
    if {[catch { run_stage "GENERATEPROGRAMMINGDATA" }]} {
        run_stage "GENERATE_FPGA_ARRAY_DATA"
    }
    catch { run_stage "GENERATEPROGRAMMINGFILE" }
}

# ------------------------------------------------------------------------------
# Section 4: Project Creation Procedure (`create_litex_project`)
# ------------------------------------------------------------------------------
proc create_litex_project {} {
    global LIBERO_PRJ PRJ_NAME LITEX_BOARD_NAME LITEX_PA4_DIE LITEX_PACKAGE GATEWARE_DIR

    puts "INFO: Creating fresh Libero SoC project '$PRJ_NAME' at $LIBERO_PRJ"
    new_project \
        -location $LIBERO_PRJ \
        -name $PRJ_NAME \
        -project_description "LiteX SmartFusion2 Minimal SoC (${LITEX_BOARD_NAME})" \
        -block_mode 0 \
        -standalone_peripheral_initialization 0 \
        -instantiate_in_smartdesign 1 \
        -ondemand_build_dh 1 \
        -use_relative_path 0 \
        -hdl {VERILOG} \
        -family {SmartFusion2} \
        -die $LITEX_PA4_DIE \
        -package $LITEX_PACKAGE \
        -speed {STD} \
        -die_voltage {1.2} \
        -part_range {COM} \
        -adv_options {IO_DEFT_STD:LVCMOS 3.3V} \
        -adv_options {PLL_SUPPLY:PLL_SUPPLY_33} \
        -adv_options {RESTRICTPROBEPINS:0} \
        -adv_options {RESTRICTSPIPINS:0} \
        -adv_options {SYSTEM_CONTROLLER_SUSPEND_MODE:0}

    project_settings \
        -verilog_mode {SYSTEM_VERILOG} \
        -vhdl_mode {VHDL_2008} \
        -abort_flow_on_sdc_errors 0

    # 4A. Build Clock & Reset SmartDesign (`sf2_clk_rst`) and Bare MSS (`m3_sys_MSS`)
    litex_create_clk_rst "sf2_clk_rst"
    litex_create_mss "m3_sys_MSS" [resolve_envm_cfg]

    # 4B. Import LiteX-generated top-level Verilog (`m2s_creative.v`) and set root
    set top_mod ""
    foreach vfile [lsort [glob -nocomplain [file join $GATEWARE_DIR "*.v"]]] {
        import_files -hdl_source $vfile
        set top_mod [file rootname [file tail $vfile]]
    }

    build_design_hierarchy
    set top_root "${top_mod}::work"
    set_root -module $top_root

    # 4C. Import LiteX physical pin constraints (`*_io.pdc`, with DEVRST_N pre-stripped)
    set imported_pdcs {}
    foreach pdcfile [glob -nocomplain [file join $GATEWARE_DIR "*_io.pdc"]] {
        if {[file size $pdcfile] > 0} {
            import_files -io_pdc $pdcfile
            set dst [file join $LIBERO_PRJ "constraint" "io" [file tail $pdcfile]]
            if {[file exists $dst]} {
                lappend imported_pdcs [file normalize $dst]
            }
        }
    }

    # 4D. Auto-derive SDC timing constraints from `FAB_CCC_0` and `MSS_CCC` PLL settings
    derive_constraints_sdc

    set sdc_files {}
    foreach s [glob -nocomplain [file join $LIBERO_PRJ "constraint" "*derived_constraints.sdc"]] {
        lappend sdc_files [file normalize $s]
    }

   
    # 4D-bis. Import optional Ethernet RMII SDC (`eth_rmii.sdc`) emitted into `$GATEWARE_DIR`
    # by `targets/future_m2s_creative_ddr2_eth.py` when `--with-ethernet` is enabled.
    # Must be appended AFTER `*derived_constraints.sdc` so derived clocks such as
    # `sf2_clk_rst/CCC_0/FAB_CCC_0_0/GL0` already exist for `set_clock_groups`.
    # 4D-bis. Import eth_rmii.sdc ONLY if the current build's IO PDC actually has Ethernet pins
    set has_eth_port 0
    foreach pdcfile $imported_pdcs {
        set fh [open $pdcfile r]
        set pdc_txt [read $fh]
        close $fh
        if {[string first "eth_clocks_ref_clk" $pdc_txt] >= 0} {
            set has_eth_port 1
            break
        }
    }

    set eth_sdc [file join $GATEWARE_DIR "eth_rmii.sdc"]
    if {$has_eth_port && [file exists $eth_sdc] && [file size $eth_sdc] > 0} {
        puts "INFO: Importing Ethernet RMII timing constraints: $eth_sdc"
        import_files -sdc $eth_sdc
        set eth_sdc_tail [file tail $eth_sdc]
        set eth_sdc_found 0
        foreach cand [list \
            [file join $LIBERO_PRJ "constraint" $eth_sdc_tail] \
            [file join $LIBERO_PRJ "constraint" "user" $eth_sdc_tail] \
        ] {
            if {[file exists $cand]} {
                lappend sdc_files [file normalize $cand]
                set eth_sdc_found 1
                break
            }
        }
        if {!$eth_sdc_found} {
            puts "WARNING: Imported $eth_sdc_tail, but could not locate it under $LIBERO_PRJ/constraint/"
        }
    }


    catch { run_tool -name {CONSTRAINT_MANAGEMENT} }

    # 4E. Bind SDC timing constraints to Synthesis/Timing and SDC+PDC to Place-and-Route
    set_tool_constraints "SYNTHESIZE"   $top_root $top_mod $sdc_files
    set_tool_constraints "VERIFYTIMING" $top_root $top_mod $sdc_files
    set_tool_constraints "PLACEROUTE"   $top_root $top_mod [concat $sdc_files $imported_pdcs]

    save_project
    puts "INFO: Project '$PRJ_NAME' initialized with top module '$top_root'."
}

# ------------------------------------------------------------------------------
# Section 5: Open Existing Project (`KEEP`) or Recreate (`CLEAN`)
# ------------------------------------------------------------------------------
if {[file exists $PRJX_FILE] && $CLEAN_FLAG ne "CLEAN"} {
    puts "INFO: Opening existing Libero project: $PRJX_FILE"
    open_project -file $PRJX_FILE
} else {
    if {[file exists $LIBERO_PRJ]} {
        puts "INFO: Removing previous Libero project directory: $LIBERO_PRJ"
        file delete -force $LIBERO_PRJ
    }
    create_litex_project
}

# ------------------------------------------------------------------------------
# Section 6: Execute Requested Flow Stage (`RUN_MODE`)
# ------------------------------------------------------------------------------
# Enable Timing-Driven Place-and-Route (TDPR), automatic min-delay/hold repair,
# and I/O register combining so RMII SDRInput/SDROutput flip-flops pack into
# I/O tile registers (minimizing Tco/pad skew across L11, L12, T6, M13, L14, L13).
set PNR_PARAMS [list "TDPR:true" "REPAIR_MIN_DELAY:true" "IOREG_COMBINING:true"]

switch -- $RUN_MODE {
    "CREATE" {
        save_project
    }
    "SYNTHESIZE" {
        run_stage "SYNTHESIZE"
        save_project
    }
    "PLACE_AND_ROUTE" {
        run_stage "SYNTHESIZE"
        run_stage "PLACEROUTE" $PNR_PARAMS
        save_project
    }
    "VERIFY_TIMING" {
        run_stage "SYNTHESIZE"
        run_stage "PLACEROUTE" $PNR_PARAMS
        run_stage "VERIFYTIMING"
        save_project
    }
    "BITFILE" {
        refresh_mss_with_envm
        run_stage "SYNTHESIZE"
        run_stage "PLACEROUTE" $PNR_PARAMS
        run_stage "VERIFYTIMING"
        generate_programming_artifacts
        save_project
    }
    "UPDATE_ENVM" {
        # Fast path: keeps existing Synthesis & Place-and-Route netlist, updates
        # ONLY the eNVM client inside `.ppd`, and programs via FlashPro!
        refresh_mss_with_envm
        generate_programming_artifacts
        run_stage "PROGRAMDEVICE" {prog_action:PROGRAM}
        save_project
    }
    "PROGRAM" {
        # Programs the already-generated `.ppd` file without re-running synthesis/P&R
        run_stage "PROGRAMDEVICE" {prog_action:PROGRAM}
        save_project
    }
    "ALL" {
        refresh_mss_with_envm
        run_stage "SYNTHESIZE"
        run_stage "PLACEROUTE" $PNR_PARAMS
        run_stage "VERIFYTIMING"
        generate_programming_artifacts
        run_stage "PROGRAMDEVICE" {prog_action:PROGRAM}
        save_project
    }
    default {
        puts "ERROR: Unsupported RUN_MODE '$RUN_MODE'"
        exit 1
    }
}

puts "INFO: Libero batch flow completed '$PRJ_NAME' in mode '$RUN_MODE'."
