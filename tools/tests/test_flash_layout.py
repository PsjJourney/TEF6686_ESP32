"""Exercise the complete upload sequence on an in-memory flash, without a board."""

import contextlib
import hashlib
import io
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from flash_layout import flash_existing, parse_table, growth_region


def table(nvs_size=0x4000, spiffs_offset=0x3C0000, extra=()):
    entries = [
        (1, 2, 0x9000, nvs_size, "nvs"),
        (0, 0, 0x10000, 0x3B0000, "app"),
        (1, 0x82, spiffs_offset, 0x40000, "spiffs"),
    ] + list(extra)
    raw = b"".join(struct.pack("<HBBII16sI", 0x50AA, kind, sub, off, size, name.encode(), 0)
                   for kind, sub, off, size, name in entries)
    raw += b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(raw).digest()
    return raw.ljust(0xC00, b"\xff")


class FlashLayoutTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = pathlib.Path(self.temp.name)
        self.firmware = self.root / "firmware.bin"
        self.firmware.write_bytes(b"new firmware" * 400)
        self.partitions = self.root / "partitions.bin"
        self.partitions.write_bytes(table(0x7000))
        self.flash = bytearray(b"\xff" * 0x400000)
        self.flash[0x8000:0x8C00] = table()
        self.nvs = bytes(range(256)) * 64
        self.flash[0x9000:0xD000] = self.nvs
        self.flash[0xE000:0x10000] = b"\x00" * 0x2000  # Old boot_app0 image
        self.commands = []
        self.failure = None
        self.corrupt_verify = False

    def run_tool(self, cmd):
        self.commands.append(cmd)
        for action in ("read_flash", "erase_region", "write_flash"):
            if action in cmd:
                args = cmd[cmd.index(action) + 1:]
                break
        if self.failure == action:
            raise subprocess.CalledProcessError(1, cmd)
        if action == "read_flash":
            off, length = int(args[0], 0), int(args[1], 0)
            content = bytes(self.flash[off:off + length])
            if self.corrupt_verify and args[2].endswith("nvs-verified.bin"):
                content = b"!" + content[1:]
            pathlib.Path(args[2]).write_bytes(content)
        elif action == "erase_region":
            off, length = map(lambda value: int(value, 0), args)
            self.flash[off:off + length] = b"\xff" * length
        else:
            for off, file in zip(args[::2], args[1::2]):
                data = pathlib.Path(file).read_bytes()
                off = int(off, 0)
                self.flash[off:off + len(data)] = data

    def upload(self, dry_run=False):
        with contextlib.redirect_stdout(io.StringIO()):
            flash_existing(["esptool"], self.firmware, self.partitions,
                           self.root / "backups", dry_run, self.run_tool)

    def test_growth_preserves_nvs_and_filesystem(self):
        filesystem = bytes(self.flash[0x3C0000:])
        self.upload()
        self.assertEqual(self.flash[0x9000:0xD000], self.nvs)
        self.assertEqual(self.flash[0xD000:0x10000], b"\xff" * 0x3000)
        self.assertEqual(self.flash[0x3C0000:], filesystem)
        self.assertEqual(parse_table(self.flash[0x8000:0x9000])["nvs"].size, 0x7000)
        backup = next((self.root / "backups").glob("*/nvs-region-before.bin"))
        self.assertEqual(backup.read_bytes()[:len(self.nvs)], self.nvs)
        self.assertEqual(backup.stat().st_mode & 0o777, 0o600)
        self.assertEqual(backup.parent.stat().st_mode & 0o777, 0o700)
        # Never boot the app in the middle of partition migration.
        for cmd in self.commands[:-1]:
            self.assertEqual(cmd[cmd.index("--after") + 1], "no_reset")
        for cmd in self.commands[1:]:
            self.assertEqual(cmd[cmd.index("--before") + 1], "no_reset")
        self.assertIn("hard_reset", self.commands[-1])

    def test_repeated_upload_only_writes_app(self):
        self.flash[0x8000:0x8C00] = table(0x7000)
        self.upload()
        self.assertEqual(len(self.commands), 2)
        write = self.commands[-1]
        self.assertEqual(write[write.index("write_flash") + 1:], ["0x10000", str(self.firmware)])
        self.assertFalse((self.root / "backups").exists())

    def test_dry_run_does_not_touch_device(self):
        self.upload(True)
        self.assertEqual(self.commands, [])

    def test_rejects_moved_filesystem_before_writes(self):
        self.flash[0x8000:0x8C00] = table(spiffs_offset=0x3D0000)
        with self.assertRaisesRegex(ValueError, "would move"):
            self.upload()
        self.assertEqual(len(self.commands), 1)

    def test_rejects_ota_data_in_extension(self):
        old = parse_table(table(extra=((1, 0, 0xE000, 0x2000, "otadata"),)))
        with self.assertRaises(ValueError):
            growth_region(old, parse_table(table(0x7000)))

    def test_rejects_shrink(self):
        with self.assertRaisesRegex(ValueError, "shrinking"):
            growth_region(parse_table(table(0x7000)), parse_table(table()))

    def test_rejects_bad_checksum_before_writes(self):
        self.flash[0x8010] ^= 1
        with self.assertRaises(ValueError):
            self.upload()
        self.assertEqual(len(self.commands), 1)

    def test_backup_failure_prevents_erase_and_upload(self):
        original = self.run_tool

        def fail_backup(cmd):
            if any(arg.endswith("nvs-region-before.bin") for arg in cmd):
                raise subprocess.CalledProcessError(1, cmd)
            original(cmd)

        self.run_tool = fail_backup
        with self.assertRaises(subprocess.CalledProcessError):
            self.upload()
        self.assertEqual(self.flash[0x9000:0xD000], self.nvs)
        self.assertFalse(any("erase_region" in cmd or "write_flash" in cmd for cmd in self.commands))

    def test_failed_erase_does_not_update_table(self):
        self.failure = "erase_region"
        with self.assertRaises(subprocess.CalledProcessError):
            self.upload()
        self.assertFalse(any("write_flash" in cmd for cmd in self.commands))
        self.assertEqual(parse_table(self.flash[0x8000:0x9000])["nvs"].size, 0x4000)

    def test_failed_verification_does_not_update_table(self):
        self.corrupt_verify = True
        with self.assertRaisesRegex(ValueError, "verification failed"):
            self.upload()
        self.assertFalse(any("write_flash" in cmd for cmd in self.commands))

    def test_factory_upload_excludes_ota_initializer(self):
        class Env(dict):
            def Replace(self, **kwargs):
                self.update(kwargs)

        env = Env(FLASH_EXTRA_IMAGES=[("0x1000", "bootloader.bin"), ("0x8000", "partitions.bin"),
                                     ("0xe000", "/framework/boot_app0.bin")])
        script = pathlib.Path(__file__).resolve().parents[1] / "factory_flash.py"
        exec(compile(script.read_text(), str(script), "exec"), {"Import": lambda name: None, "env": env})
        self.assertEqual(env["FLASH_EXTRA_IMAGES"], [("0x1000", "bootloader.bin"), ("0x8000", "partitions.bin")])


if __name__ == "__main__":
    unittest.main()
