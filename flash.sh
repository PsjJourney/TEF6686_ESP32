#!/usr/bin/env bash
# Flash TEF6686_ESP32 firmware on macOS (Homebrew PlatformIO).
# Usage: ./flash.sh [env] [port] [--monitor]
#   env: PlatformIO env from platformio.ini (default: esp32)
#   port: serial device (default: auto-detect /dev/cu.usbserial-* etc.)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"

ENV_NAME="esp32"
PORT=""
MONITOR=0
for arg in "$@"; do
  case "$arg" in
    --monitor|-m) MONITOR=1 ;;
    -h|--help)
      echo "Usage: $0 [env] [port] [--monitor]"
      exit 0 ;;
    /dev/*) PORT="$arg" ;;
    *) ENV_NAME="$arg" ;;
  esac
done

if [ -z "$PORT" ]; then
  for pattern in /dev/cu.usbserial-* /dev/cu.wchusbserial* /dev/cu.usbmodem*; do
    if [ -e "$pattern" ]; then PORT="$pattern"; break; fi
  done
fi
if [ -z "$PORT" ]; then
  echo "ERROR: no USB serial port found. Connect the board and retry." >&2
  exit 1
fi

PIO_BIN="$(command -v pio || command -v platformio || true)"
if [ -z "$PIO_BIN" ]; then
  echo "ERROR: PlatformIO not found. Install with: brew install platformio" >&2
  exit 1
fi
PIO_DIR="$(dirname "$(python3 -c 'import os,sys;print(os.path.realpath(sys.argv[1]))' "$PIO_BIN")")"
PIO_PY="$PIO_DIR/python"
if [ ! -x "$PIO_PY" ]; then
  echo "ERROR: PlatformIO Python not found at $PIO_PY" >&2
  exit 1
fi

FW=".pio/build/$ENV_NAME/firmware.bin"
if [ ! -f "$FW" ]; then
  echo "Firmware missing, building $ENV_NAME ..."
  "$PIO_BIN" run -e "$ENV_NAME"
fi

echo "Port: $PORT   Env: $ENV_NAME"
echo "When 'Waiting ... bootloader' appears: hold BOOT, tap RST, release RST, keep BOOT ~2s."
echo "Release BOOT after 'Board detected, starting flash.'"

CMD=("$PIO_PY" tools/build.py "$ENV_NAME" --upload-only --port "$PORT" --wait 120)
if [ "$MONITOR" -eq 1 ]; then CMD+=(--monitor); fi
"${CMD[@]}"
