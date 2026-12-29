#!/usr/bin/env bash
# ==============================================================================
# File    : scripts/sf2_openocd.sh
# Purpose : Standalone SoftConsole OpenOCD JTAG utility for SmartFusion2 M2S025.
#
# Supported subcommands:
#   1. flash-envm <image.bin> [M2S025] [port]
#      Programs ONLY SmartFusion2 eNVM (0x60000000) — zero FPGA fabric wear!
#   2. run-esram  <image.bin> [M2S025] [port]
#      Uploads <image.bin> directly into 64 KB eSRAM (0x20000000), sets VTOR,
#      MSP, and PC, and starts execution immediately — zero flash wear!
#   3. server     [""]        [M2S025] [port] [gdb_port]
#      Starts a persistent OpenOCD GDB server (default TCP port 3333).
# ==============================================================================
set -euo pipefail

MODE="${1:-}"
TARGET_FILE="${2:-}"
DEVICE="${3:-M2S025}"
FLASHPRO_PORT="${4:-}"
GDB_PORT="${5:-3333}"

if [[ -z "${MODE}" ]]; then
    echo "Usage:"
    echo "  bash scripts/sf2_openocd.sh flash-envm <image.bin> [M2S025] [flashpro_port]"
    echo "  bash scripts/sf2_openocd.sh run-esram  <image.bin> [M2S025] [flashpro_port]"
    echo "  bash scripts/sf2_openocd.sh server     [\"\"]        [M2S025] [flashpro_port] [3333]"
    exit 1
fi

# Auto-detect Microchip SoftConsole OpenOCD binary if OPENOCD_BIN is not set
OPENOCD_BIN="${OPENOCD_BIN:-}"
if [[ -z "${OPENOCD_BIN}" ]]; then
    for cand in /opt/microchip/SoftConsole*/openocd/bin/openocd \
                /opt/microchip/SoftConsole/SoftConsole*/openocd/bin/openocd \
                /opt/microsemi/SoftConsole*/openocd/bin/openocd; do
        if [[ -x "${cand}" ]]; then
            OPENOCD_BIN="${cand}"
            break
        fi
    done
fi
OPENOCD_BIN="${OPENOCD_BIN:-openocd}"
SCRIPTS_DIR="$(cd "$(dirname "${OPENOCD_BIN}")/../share/openocd/scripts" 2>/dev/null && pwd || true)"

ARGS=()
[[ -n "${SCRIPTS_DIR}" ]] && ARGS+=(-s "${SCRIPTS_DIR}")
ARGS+=(-c "set DEVICE ${DEVICE}")
[[ -n "${FLASHPRO_PORT}" ]] && ARGS+=(-c "microsemi_flashpro port ${FLASHPRO_PORT}")
ARGS+=(-f "board/microsemi-cortex-m3.cfg")
ARGS+=(-c 'proc sf2_mrw {a} { set v(0) 0; mem2array v 32 $a 1; return $v(0) }')

case "${MODE}" in
    server)
        echo "[SF2-OpenOCD] Starting GDB server on :${GDB_PORT} for ${DEVICE}..."
        exec "${OPENOCD_BIN}" "${ARGS[@]}" -c "gdb_port ${GDB_PORT}"
        ;;
    run-esram)
        [[ -f "${TARGET_FILE}" ]] || { echo "ERROR: File not found: ${TARGET_FILE}"; exit 1; }
        TARGET_ABS="$(realpath "${TARGET_FILE}")"
        echo "[SF2-OpenOCD] Uploading & running ${TARGET_ABS} in eSRAM (0x20000000)..."
        exec "${OPENOCD_BIN}" "${ARGS[@]}" \
            -c "init" \
            -c "${DEVICE}.cpu configure -work-area-phys 0x2000F000 -work-area-size 0x1000" \
            -c "reset halt" \
            -c "load_image {${TARGET_ABS}} 0x20000000 bin" \
            -c "verify_image {${TARGET_ABS}} 0x20000000 bin" \
            -c "mww 0xE000ED08 0x20000000" \
            -c "reg sp [sf2_mrw 0x20000000]" \
            -c "reg pc [sf2_mrw 0x20000004]" \
            -c "resume" \
            -c "shutdown"
        ;;
    flash|flash-envm)
        [[ -f "${TARGET_FILE}" ]] || { echo "ERROR: File not found: ${TARGET_FILE}"; exit 1; }
        TARGET_ABS="$(realpath "${TARGET_FILE}")"
        echo "[SF2-OpenOCD] Flashing ${TARGET_ABS} to eNVM (0x60000000)..."
        exec "${OPENOCD_BIN}" "${ARGS[@]}" \
            -c "init" \
            -c "reset init" \
            -c "mww 0x4003800c [expr {([sf2_mrw 0x4003800c] & 0xffffe01f) | 0x00001fe0}]" \
            -c "flash write_image {${TARGET_ABS}} 0x60000000 bin" \
            -c "verify_image {${TARGET_ABS}} 0x60000000 bin" \
            -c "reset run" \
            -c "shutdown"
        ;;
    *)
        echo "ERROR: Unknown mode '${MODE}'. Expected flash-envm, run-esram, or server."
        exit 1
        ;;
esac
