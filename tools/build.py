#!/usr/bin/env python3
"""Build helper for TEF6686_ESP32 (PlatformIO).

Examples (run from anywhere):
    python tools/build.py                    # build every env in platformio.ini
    python tools/build.py dp666              # build one env
    python tools/build.py dp666 attaky --release
    python tools/build.py attaky --upload --monitor
    python tools/build.py dp666 COM3 --upload
    python tools/build.py dp666 --upload-only
    python tools/build.py --list

Pure standard library; requires PlatformIO Core (`pio`) on PATH or in
~/.platformio/penv.
"""

import argparse
import configparser
import os
import re
import shlex
import shutil
import subprocess
import sys
import time
from pathlib import Path

from flash_layout import flash_existing

ROOT = Path(__file__).resolve().parent.parent
INI = ROOT / "platformio.ini"


def find_pio():
    """Locate the PlatformIO CLI, including its bundled penv on Windows."""
    # This pinned SuperOmega toolchain supports Python 3.10 through 3.14.
    # Prefer the dedicated environment over a newer system/Homebrew Python.
    dedicated = Path.home() / ".platformio" / "penv-superomega"
    preferred = dedicated / ("Scripts/pio.exe" if os.name == "nt" else "bin/pio")
    if preferred.is_file():
        return str(preferred)
    for name in ("pio", "platformio"):
        found = shutil.which(name)
        if found:
            return found
    home = Path.home()
    candidates = [
        home / ".platformio" / "penv" / "Scripts" / "pio.exe",
        home / ".platformio" / "penv" / "bin" / "pio",
    ]
    for candidate in candidates:
        if candidate.is_file():
            return str(candidate)
    return None


def find_pio_python(pio, esptool):
    """Find an interpreter with all dependencies of the installed esptool.

    pioarduino installs uploader dependencies in its shared penv, even when
    PlatformIO itself is launched from a separate Python environment.
    """
    candidates = []
    if pio:
        sibling = Path(pio).resolve().parent / ("python.exe" if os.name == "nt" else "python")
        candidates.append(sibling)
    candidates.append(Path.home() / ".platformio" / "penv" /
                      ("Scripts/python.exe" if os.name == "nt" else "bin/python"))
    candidates.append(Path(sys.executable))
    for candidate in dict.fromkeys(candidates):
        if not candidate.is_file():
            continue
        try:
            result = subprocess.run([str(candidate), esptool, "version"],
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                    timeout=10)
            if result.returncode == 0:
                return str(candidate)
        except (OSError, subprocess.TimeoutExpired):
            pass
    return None


def find_esptool():
    """Locate PlatformIO's bundled esptool.py."""
    packages = Path.home() / ".platformio" / "packages"
    candidates = [packages / "tool-esptoolpy" / "esptool.py"]
    candidates.extend(sorted(packages.glob("tool-esptoolpy*/esptool.py"), reverse=True))
    for candidate in candidates:
        if candidate.is_file():
            return str(candidate)
    return None


def load_config():
    if not INI.is_file():
        raise RuntimeError("platformio.ini not found in %s" % ROOT)
    parser = configparser.ConfigParser(interpolation=None, strict=False)
    parser.optionxform = str  # keep case of keys such as build_flags
    parser.read(INI, encoding="utf-8")
    return parser


def envs_from_config(cfg):
    return [s[4:] for s in cfg.sections() if s.startswith("env:")]


def max_size_for(cfg, env, seen=None):
    """Resolve board_upload.maximum_size, following `extends` chains."""
    seen = seen or set()
    section = "env:" + env
    if section in seen or section not in cfg:
        return None
    seen.add(section)
    if cfg.has_option(section, "board_upload.maximum_size"):
        raw = cfg.get(section, "board_upload.maximum_size").split(";", 1)[0].strip()
        try:
            return int(raw, 0)
        except ValueError:
            return None
    parent = cfg.get(section, "extends", fallback="").strip()
    if parent.startswith("env:"):
        return max_size_for(cfg, parent[4:], seen)
    return None


def build_dir_for(cfg):
    """Resolve [platformio] build_dir (default: .pio/build)."""
    raw = cfg.get("platformio", "build_dir", fallback=".pio/build").strip()
    path = Path(raw)
    return path if path.is_absolute() else ROOT / path


def run(cmd, dry_run=False):
    print("+ " + shlex.join(cmd), flush=True)
    if dry_run:
        return 0
    return subprocess.run(cmd, cwd=str(ROOT)).returncode


def check_firmware_size(env, limit, build_dir, dry_run=False):
    firmware = build_dir / env / "firmware.bin"
    if dry_run:
        return True
    if not firmware.is_file():
        print("ERROR: %s was not produced" % firmware, file=sys.stderr)
        return False
    size = firmware.stat().st_size
    if limit:
        pct = size / limit * 100
        status = "OK" if size <= limit else "TOO LARGE"
        print("[%s] firmware.bin: %d / %d bytes (%.1f%%) - %s"
              % (env, size, limit, pct, status))
        if size > limit:
            print("ERROR: firmware exceeds board_upload.maximum_size and will not boot!",
                  file=sys.stderr)
            return False
    else:
        print("[%s] firmware.bin: %d bytes" % (env, size))
    return True


def release(env, build_dir, dry_run=False):
    """Copy the flashable images to firmware/<env>/ for distribution."""
    src_dir = build_dir / env
    dst_dir = ROOT / "firmware" / env
    names = ("firmware.bin", "bootloader.bin", "partitions.bin")
    missing = [n for n in names if not (src_dir / n).is_file()]
    if missing and not dry_run:
        print("ERROR: missing image(s) for %s: %s" % (env, ", ".join(missing)),
              file=sys.stderr)
        return False
    if dry_run:
        print("+ would copy %s -> %s" % (", ".join(names), dst_dir))
        return True
    dst_dir.mkdir(parents=True, exist_ok=True)
    for name in names:
        shutil.copy2(src_dir / name, dst_dir / name)
    print("[%s] released to %s" % (env, dst_dir))
    return True


def normalize_argv(argv):
    """Accept a bare COM3 or /dev/ttyUSB0 anywhere in the argument list."""
    port = None
    rest = []
    i = 0
    while i < len(argv):
        token = argv[i]
        if token in ("-p", "--port") and i + 1 < len(argv):
            rest.extend([token, argv[i + 1]])
            i += 2
            continue
        if re.fullmatch(r"COM\d+", token, re.I) or token.startswith("/dev/"):
            if port is None:
                port = token
        else:
            rest.append(token)
        i += 1
    return rest, port


def main():
    parser = argparse.ArgumentParser(
        description="Build TEF6686_ESP32 firmware with PlatformIO",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=__doc__,
    )
    parser.add_argument("envs", nargs="*", help="environment name(s); default: all")
    parser.add_argument("-e", "--env", action="append", default=[],
                        help="environment name (repeatable or comma-separated)")
    parser.add_argument("--list", action="store_true", help="list build environments")
    parser.add_argument("--clean", action="store_true", help="clean build files first")
    parser.add_argument("--upload", action="store_true", help="upload after building")
    parser.add_argument("--upload-only", action="store_true",
                        help="upload the existing firmware.bin without rebuilding")
    parser.add_argument("--wait", type=int, metavar="SEC", default=0,
                        help="wait up to SEC seconds for the board to enter bootloader before flashing")
    parser.add_argument("--port", "-p", help="serial port for upload/monitor (e.g. COM3)")
    parser.add_argument("--monitor", "-m", action="store_true", help="open serial monitor")
    parser.add_argument("--release", action="store_true",
                        help="copy flashable images into firmware/<env>/")
    parser.add_argument("--no-size-check", action="store_true",
                        help="skip the firmware size limit check")
    parser.add_argument("--dry-run", action="store_true",
                        help="print commands without running them")
    argv, detected_port = normalize_argv(sys.argv[1:])
    args = parser.parse_args(argv)
    if args.port is None:
        args.port = detected_port

    try:
        cfg = load_config()
        available = envs_from_config(cfg)
    except (OSError, configparser.Error) as exc:
        print("ERROR: %s" % exc, file=sys.stderr)
        return 2

    if args.list:
        print("Build environments in %s:" % INI.name)
        for env in available:
            limit = max_size_for(cfg, env)
            print("  %-10s max firmware: %s" %
                  (env, ("%d bytes" % limit) if limit else "(not set)"))
        return 0

    requested = [e for item in args.env for e in item.split(",") if e]
    requested += [e for item in args.envs for e in item.split(",") if e]
    upload = args.upload or args.upload_only
    if args.upload_only and args.clean:
        print("ERROR: --upload-only cannot be combined with --clean", file=sys.stderr)
        return 2
    if not requested or "all" in requested:
        selected = available
    else:
        unknown = [e for e in requested if e not in available]
        if unknown:
            print("ERROR: unknown environment(s): %s\nAvailable: %s"
                  % (", ".join(unknown), ", ".join(available)), file=sys.stderr)
            return 2
        selected = list(dict.fromkeys(requested))

    if args.monitor and len(selected) != 1:
        print("ERROR: --monitor requires exactly one environment", file=sys.stderr)
        return 2

    pio = find_pio()
    if not pio and not args.dry_run:
        print("ERROR: PlatformIO CLI ('pio') not found.\n"
              "Install it with: python -m pip install platformio", file=sys.stderr)
        return 2

    build_dir = build_dir_for(cfg)
    for env in selected:
        print("\n=== [%s] ===" % env, flush=True)
        if args.clean:
            if run([pio, "run", "-e", env, "-t", "clean"], args.dry_run) != 0:
                return 1
        if not args.upload_only:
            if run([pio, "run", "-e", env], args.dry_run) != 0:
                return 1
        if not args.no_size_check:
            if not check_firmware_size(env, max_size_for(cfg, env), build_dir, args.dry_run):
                return 1
        if args.release:
            if not release(env, build_dir, args.dry_run):
                return 1
        if upload:
            # Check the on-device layout as well: app-only flashing would leave
            # old devices using the undersized NVS partition forever.
            esp = find_esptool()
            fw = build_dir / env / "firmware.bin"
            if not esp or not fw.is_file():
                print("ERROR: esptool.py or %s not found; build first" % fw, file=sys.stderr)
                return 2
            board = cfg.get("env:" + env, "board", fallback="")
            chip = "esp32s3" if "s3" in board else "esp32"
            python = find_pio_python(pio, esp)
            if not python:
                print("ERROR: no Python environment can run the installed esptool; rebuild to install its dependencies",
                      file=sys.stderr)
                return 2
            cmd = [python, esp, "--chip", chip]
            if args.port:
                cmd += ["--port", args.port]
            if args.wait > 0 and not args.dry_run:
                probe = cmd + ["--after", "no_reset", "chip_id"]
                deadline = time.monotonic() + args.wait
                print("Waiting up to %d s for ESP32 bootloader on %s ..."
                      % (args.wait, args.port or "auto"), flush=True)
                while True:
                    if subprocess.run(probe, cwd=str(ROOT),
                                      stdout=subprocess.DEVNULL,
                                      stderr=subprocess.DEVNULL).returncode == 0:
                        print("Board detected, starting flash.", flush=True)
                        break
                    if time.monotonic() >= deadline:
                        print("ERROR: board did not respond within %d s. "
                              "Hold BOOT and press RST, or reconnect USB."
                              % args.wait, file=sys.stderr)
                        return 1
                    time.sleep(2)
            try:
                flash_existing(cmd, fw, build_dir / env / "partitions.bin",
                               ROOT / ".flash-backups" / env, args.dry_run)
            except (OSError, ValueError, subprocess.CalledProcessError) as exc:
                print("ERROR: %s" % exc, file=sys.stderr)
                return 1
        if args.monitor:
            cmd = [pio, "device", "monitor", "-e", env]
            if args.port:
                cmd += ["-p", args.port]
            if run(cmd, args.dry_run) != 0:
                return 1

    print("\nDone: %s" % ", ".join(selected))
    return 0


if __name__ == "__main__":
    sys.exit(main())
