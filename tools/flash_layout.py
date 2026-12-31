"""Update an existing factory layout, allowing only in-place NVS growth into unused space.

The old NVS prefix is never erased or rewritten. Keep the CPU in its bootloader
between operations so the running application cannot change the backup or start
using the expanded partition before its new pages have been erased.
"""

import hashlib
import os
import shlex
import struct
import subprocess
import tempfile
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path

TABLE_OFFSET = 0x8000
SECTOR = 0x1000


@dataclass(frozen=True)
class Partition:
    name: str
    type: int
    subtype: int
    offset: int
    size: int
    flags: int = 0


def parse_table(data):
    """Read the ESP-IDF binary table, checking its optional checksum and overlaps."""
    result = {}
    checksum_seen = False
    terminated = False
    for pos in range(0, min(len(data), 0xC00), 32):
        entry = data[pos:pos + 32]
        if entry == b"\xff" * 32:
            terminated = True
            break
        if entry[:2] == b"\xeb\xeb":
            if checksum_seen or entry[16:] != hashlib.md5(data[:pos]).digest():
                raise ValueError("Invalid partition table checksum")
            checksum_seen = True
            continue
        if len(entry) != 32 or entry[:2] != b"\xaa\x50" or checksum_seen:
            raise ValueError("Invalid or unsupported partition table")
        _, kind, sub, offset, size, name, flags = struct.unpack("<HBBII16sI", entry)
        name = name.split(b"\0", 1)[0].decode("ascii")
        if not name or name in result or not size or flags:
            raise ValueError("Duplicate, encrypted or unsupported partition")
        if offset % SECTOR or size % SECTOR or (kind == 0 and offset % 0x10000):
            raise ValueError("Unaligned partition")
        result[name] = Partition(name, kind, sub, offset, size, flags)
    if not result or not terminated:
        raise ValueError("Missing partition table; use PlatformIO for the initial board flash")
    end = TABLE_OFFSET + SECTOR
    for part in sorted(result.values(), key=lambda p: p.offset):
        if part.offset < end:
            raise ValueError("Overlapping partitions")
        end = part.offset + part.size
    return result


def growth_region(old, new):
    """Reject every layout change except enlarging NVS into an unallocated gap."""
    if set(old) != set(new) or "nvs" not in old:
        raise ValueError("Device partition layout differs; no automatic migration was performed")
    for name in old:
        if name != "nvs" and old[name] != new[name]:
            raise ValueError("Partition %s would move or change; refusing to overwrite data" % name)
    before, after = old["nvs"], new["nvs"]
    if (before.type, before.subtype, before.offset, before.flags) != (after.type, after.subtype, after.offset, after.flags):
        raise ValueError("NVS must retain its type, flags and start address")
    if (after.type, after.subtype) != (1, 2) or after.size < before.size:
        raise ValueError("NVS shrinking or replacement is not supported")
    start = before.offset + before.size
    end = after.offset + after.size
    for part in old.values():
        if part.name != "nvs" and part.offset < end and part.offset + part.size > start:
            raise ValueError("NVS growth would erase an existing partition")
    return start, after.size - before.size


def flash_existing(prefix, firmware, table_file, backup_root, dry_run=False, runner=None):
    """prefix is the esptool Python command including chip and optional serial port."""
    def command(args):
        cmd = prefix + args
        print("+ " + shlex.join(map(str, cmd)), flush=True)
        if runner is None:
            subprocess.run(cmd, check=True)
        else:
            runner(cmd)

    firmware, table_file = Path(firmware), Path(table_file)
    new = parse_table(table_file.read_bytes())
    apps = [p for p in new.values() if p.type == 0]
    if len(apps) != 1 or apps[0].subtype != 0:
        raise ValueError("This uploader requires one factory application")
    if firmware.stat().st_size > apps[0].size:
        raise ValueError("Firmware does not fit the application partition")
    if dry_run:
        print("Would read the device partition table, back up NVS before growth, and verify the preserved bytes.")
        print("Would write firmware at %s; update the partition table only if compatible." % hex(apps[0].offset))
        return

    with tempfile.TemporaryDirectory(prefix="tef-flash-") as temp:
        work = Path(temp)
        current_table = work / "partitions.bin"
        command(["--after", "no_reset", "read_flash", hex(TABLE_OFFSET), hex(SECTOR), str(current_table)])
        old = parse_table(current_table.read_bytes())
        start, length = growth_region(old, new)
        keep = ["--before", "no_reset", "--after", "no_reset"]
        if length:
            backup_root = Path(backup_root)
            backup_root.mkdir(parents=True, exist_ok=True, mode=0o700)
            backup = Path(tempfile.mkdtemp(prefix=datetime.now().strftime("%Y%m%d-%H%M%S-"), dir=backup_root))
            os.chmod(backup, 0o700)
            saved_table = backup / "partitions-before.bin"
            saved_table.write_bytes(current_table.read_bytes())
            saved_table.chmod(0o600)
            saved_nvs = backup / "nvs-region-before.bin"
            # Include the unused extension in the backup; only its bytes may be erased.
            command(keep + ["read_flash", hex(new["nvs"].offset), hex(new["nvs"].size), str(saved_nvs)])
            saved_nvs.chmod(0o600)
            before = saved_nvs.read_bytes()
            if len(before) != new["nvs"].size:
                raise ValueError("Incomplete NVS backup; refusing to erase")
            print("NVS backup: %s" % backup, flush=True)
            print("Growing NVS from %d to %d bytes; only unused range %s..%s is erased." %
                  (old["nvs"].size, new["nvs"].size, hex(start), hex(start + length)), flush=True)
            command(keep + ["erase_region", hex(start), hex(length)])
            verified = work / "nvs-verified.bin"
            command(keep + ["read_flash", hex(new["nvs"].offset), hex(new["nvs"].size), str(verified)])
            expected = before[:old["nvs"].size] + b"\xff" * length
            if verified.read_bytes() != expected:
                raise ValueError("NVS preservation/erase verification failed; partition table was not updated")
            print("Existing NVS data preserved and new pages verified blank.", flush=True)

        images = []
        if old != new:
            images += [hex(TABLE_OFFSET), str(table_file)]
        images += [hex(apps[0].offset), str(firmware)]
        command(["--before", "no_reset", "--after", "hard_reset", "write_flash"] + images)
