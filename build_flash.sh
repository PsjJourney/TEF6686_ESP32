#!/usr/bin/env bash
# 编译并烧录 TEF6686_ESP32（macOS / Homebrew PlatformIO）
# 用法: bash build_flash.sh [env] [port] [--monitor] [--skip-build]
#   env:  platformio.ini 中的环境名，默认 dp666
#   port: 串口设备，默认自动探测
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"

ENV_NAME="dp666"
PORT=""
MONITOR=0
SKIP_BUILD=0
for arg in "$@"; do
  case "$arg" in
    --monitor|-m) MONITOR=1 ;;
    --skip-build) SKIP_BUILD=1 ;;
    -h|--help)
      echo "Usage: $0 [env] [port] [--monitor] [--skip-build]" >&2
      exit 0 ;;
    /dev/*|COM*) PORT="$arg" ;;
    *) ENV_NAME="$arg" ;;
  esac
done

# 1) 定位 PlatformIO 及其自带 Python（含 pyserial）
PIO_BIN="$(command -v pio || command -v platformio || true)"
if [ -x "$HOME/.platformio/penv-superomega/bin/pio" ]; then
  PIO_BIN="$HOME/.platformio/penv-superomega/bin/pio"
fi
if [ -z "$PIO_BIN" ]; then
  echo "ERROR: 未找到 PlatformIO，请先执行: brew install platformio" >&2
  exit 1
fi
PIO_REAL="$(python3 -c 'import os,sys;print(os.path.realpath(sys.argv[1]))' "$PIO_BIN")"
PIO_PY="$(dirname "$PIO_REAL")/python"
if [ ! -x "$PIO_PY" ]; then
  echo "ERROR: 未找到 PlatformIO Python: $PIO_PY" >&2
  exit 1
fi
"$PIO_PY" -c 'import serial' 2>/dev/null || {
  echo "ERROR: PlatformIO Python 缺少 pyserial" >&2; exit 1; }

# 2) 若目标环境依赖未齐，复用已缓存的 esp32 依赖（规避 GitHub 克隆超时）
for dep in Hash PNGdec RX8010SJ; do
  if [ ! -d ".pio/libdeps/$ENV_NAME/$dep" ] && [ -d ".pio/libdeps/esp32/$dep" ]; then
    mkdir -p ".pio/libdeps/$ENV_NAME"
    cp -R ".pio/libdeps/esp32/$dep" ".pio/libdeps/$ENV_NAME/$dep"
    echo "Reused cached libdep: $dep"
  fi
done

# 3) 先编译
if [ "$SKIP_BUILD" -eq 0 ]; then
  echo "=== Building $ENV_NAME ==="
  "$PIO_BIN" run -e "$ENV_NAME"
fi
FW=".pio/build/$ENV_NAME/firmware.bin"
if [ ! -f "$FW" ]; then
  echo "ERROR: 固件不存在: $FW" >&2
  exit 1
fi
ls -lh "$FW"

# 4) 探测串口
if [ -z "$PORT" ]; then
  for pattern in /dev/cu.usbserial-* /dev/cu.wchusbserial* /dev/cu.usbmodem*; do
    if [ -e "$pattern" ]; then PORT="$pattern"; break; fi
  done
fi
if [ -z "$PORT" ]; then
  echo "ERROR: 未找到 USB 串口，请连接设备后重试" >&2
  exit 1
fi

echo "=== Flashing $FW -> $PORT (115200) ==="
echo "将核对设备分区；需要扩容 NVS 时先备份并校验原有设置。"
echo "出现 'Waiting ... bootloader' 时：按住 BOOT → 点按 RST → 松开 RST → 保持 BOOT 约 2 秒"
echo "出现 'Board detected, starting flash.' 后再松开 BOOT"
CMD=("$PIO_PY" tools/build.py "$ENV_NAME" --upload-only --port "$PORT" --wait 120)
if [ "$MONITOR" -eq 1 ]; then CMD+=(--monitor); fi
"${CMD[@]}"
echo "=== Done ==="
