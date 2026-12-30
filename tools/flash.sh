#!/usr/bin/env bash
# Flashes an ELF with picotool - only with an explicit serial number (other boards share this PC).
#   tools/flash.sh [--ser <SERIAL>] <elf>      (or set MP3PW_SERIAL)
#   tools/flash.sh --bootsel <elf>             (first flash: exactly one board in BOOTSEL mode)
# --bootsel: the number of boards in BOOTSEL mode is taken from the Windows device list (RP2 Boot interfaces,
# VID_2E8A&PID_0003 (RP2040) or PID_000F (RP2350) &MI_01); picotool info prints no serial for a BOOTSEL board.
# The load runs without -f and without --ser, so picotool only touches boards in BOOTSEL mode and a running
# board is never touched.
# SERIAL (--ser / MP3PW_SERIAL) is exactly 16 hex characters: the application USB serial of a running board.
set -euo pipefail
PICOTOOL="${PICOTOOL:-picotool}"   # picotool from PATH, or set PICOTOOL=/path/to/picotool
usage() { echo "usage: tools/flash.sh [--ser <SERIAL>|--bootsel] <elf>" >&2; exit 1; }
ser_opt=""
bootsel=0
while [ $# -gt 0 ]; do
    case "$1" in
        --ser)
            if [ $# -lt 2 ] || [[ "$2" == -* ]]; then
                echo "--ser needs a serial number value" >&2
                exit 1
            fi
            ser_opt="$2"; shift 2 ;;
        --bootsel) bootsel=1; shift ;;
        *) break ;;
    esac
done
elf="${1:-}"
[ -n "$elf" ] || usage
[ $# -eq 1 ] || usage
if [ -n "$ser_opt" ] && [ "$bootsel" = 1 ]; then
    echo "--ser and --bootsel cannot be used together" >&2
    exit 1
fi
if ! command -v "$PICOTOOL" >/dev/null 2>&1; then
    echo "picotool not found: $PICOTOOL" >&2
    exit 2
fi
if [ "$bootsel" = 1 ]; then
    ps_rc=0
    ps_out=$(powershell -NoProfile -Command "@(Get-PnpDevice -PresentOnly | Where-Object { \$_.InstanceId -match 'VID_2E8A&PID_(0003|000F)&MI_01' }).Count" 2>&1 | tr -d '\r') || ps_rc=$?
    if [ "$ps_rc" != 0 ] || ! [[ "$ps_out" =~ ^[0-9]+$ ]]; then
        echo "could not count BOOTSEL boards via PowerShell (exit $ps_rc, output: '$ps_out')" >&2
        exit 1
    fi
    if [ "$ps_out" != 1 ]; then
        echo "expected exactly one board in BOOTSEL mode, found $ps_out" >&2
        exit 1
    fi
    echo "BOOTSEL board found (one RP2 Boot interface)" >&2
    load_rc=0
    "$PICOTOOL" load -x "$elf" || load_rc=$?
    if [ "$load_rc" != 0 ]; then
        echo "picotool load failed (exit $load_rc)" >&2
        exit 1
    fi
    exit 0
fi
ser="${ser_opt:-${MP3PW_SERIAL:-}}"
ser="${ser^^}"
if [ -z "$ser" ]; then
    echo "no serial number: use --ser <SERIAL>, MP3PW_SERIAL or --bootsel (first flash)" >&2
    exit 1
fi
if ! [[ "$ser" =~ ^[0-9A-Fa-f]{16}$ ]]; then
    echo "invalid serial number '$ser': expected exactly 16 hex characters" >&2
    exit 1
fi
load_rc=0
"$PICOTOOL" load -x -f --ser "$ser" "$elf" || load_rc=$?
if [ "$load_rc" != 0 ]; then
    echo "picotool load failed (exit $load_rc)" >&2
    exit 1
fi
