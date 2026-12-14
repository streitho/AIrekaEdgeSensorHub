#!/data/data/com.termux/files/usr/bin/bash
# flash_mr60fda2.sh
# Flashes the compiled Seeed Studio MR60FDA2 (XIAO ESP32-C6) Sensor-Hub firmware
# over Android Termux USB-OTG (or standard Linux/macOS esptool serial port).
# Pass --wait to poll until the USB-OTG device enumerates.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
WAIT_MODE=0
if [ "${1:-}" = "--wait" ]; then
    WAIT_MODE=1
    shift
fi

BIN="${1:-$SCRIPT_DIR/firmware/mr60fda2_esp32c6/dist/mr60fda2_sensorhub_merged.bin}"
FLASHER="$SCRIPT_DIR/firmware/mr60fda2_esp32c6/tools/termux_flash.py"

if [ ! -f "$BIN" ]; then
    echo "Error: Firmware binary not found at: $BIN" >&2
    exit 1
fi

if command -v termux-usb >/dev/null 2>&1; then
    DEV=""
    if [ "$WAIT_MODE" -eq 1 ]; then
        echo "Waiting for MR60FDA2 (XIAO ESP32-C6) to enumerate on USB-OTG (Ctrl+C to cancel)..."
        for _ in $(seq 1 120); do
            DEV="$(termux-usb -l | python3 -c 'import json,sys; d=json.load(sys.stdin); print(d[0] if d else "")')"
            if [ -n "$DEV" ]; then
                break
            fi
            sleep 1
        done
    else
        DEV="$(termux-usb -l | python3 -c 'import json,sys; d=json.load(sys.stdin); print(d[0] if d else "")')"
    fi

    if [ -z "$DEV" ]; then
        echo "No USB device detected via termux-usb -l."
        echo "Plug the MR60FDA2 (XIAO ESP32-C6) into your phone's USB-C OTG port and run:"
        echo "  ./flash_mr60fda2.sh --wait"
        exit 1
    fi
    echo "=== Requesting Android USB-OTG permission & flashing MR60FDA2 (ESP32-C6) on $DEV ==="
    termux-usb -r "$DEV"
    exec termux-usb -E -e "python3 $FLASHER --chip esp32c6 --offset 0x0 --bin $BIN" "$DEV"
else
    PORT="${ESPPORT:-/dev/ttyACM0}"
    echo "=== Flashing MR60FDA2 (ESP32-C6) via esptool on $PORT ==="
    exec esptool.py --chip esp32c6 --port "$PORT" --baud 460800 \
        --before usb_reset --after hard_reset write_flash -z 0x0 "$BIN"
fi
