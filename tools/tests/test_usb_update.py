"""Exercise updater acknowledgements and recovery without writing a device."""
import contextlib
import hashlib
import io
import json
import pathlib
import struct
import sys
import tempfile
import types
import unittest
from unittest.mock import patch

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import dp666
from test_flash_layout import table


class Port:
    def __init__(self, final=b'D', sector=b'K'):
        self.final, self.sector = final, sector
        self.writes = []
        self.closed = False
        self.baudrate = 0
        self.pending = b''
        self.write_sizes = []

    def open(self):
        assert self.dtr is False and self.rts is False
        assert self.baudrate == 115200

    def close(self):
        self.closed = True

    def reset_input_buffer(self):
        pass

    def flush(self):
        pass

    def write(self, data):
        self.write_sizes.append(len(data))
        if self.pending or data.startswith(b'\xa5'):
            self.pending += data
            if len(self.pending) == 4103:
                self.writes.append(self.pending)
                self.pending = b''
        else:
            self.writes.append(data)
        return len(data)

    def read(self, size):
        if self.writes[-1].startswith(b'\n~U'):
            return b'~U ok\n'
        return self.final if self.writes[-1] == b'\x5a' else self.sector


class UsbUpdateTest(unittest.TestCase):
    def run_update(self, port, check=False):
        with tempfile.TemporaryDirectory() as d:
            firmware = pathlib.Path(d) / 'firmware.bin'
            firmware.write_bytes(b'\xe9' * 5000)
            with patch.dict(sys.modules, {'serial': types.SimpleNamespace(Serial=lambda: port)}), \
                    patch.object(dp666.time, 'sleep'), contextlib.redirect_stdout(io.StringIO()):
                dp666.update('test-port', check, firmware)

    def test_check_only_protocol_and_first_sector_last(self):
        port = Port()
        self.run_update(port, check=True)
        self.assertEqual(port.writes[0], b'\n~U2,1\n')
        self.assertEqual([struct.unpack('<H', p[1:3])[0] for p in port.writes[1:-1]], [1, 0])
        self.assertEqual(port.writes[-1], b'\x5a')
        self.assertLessEqual(max(port.write_sizes), 128)
        self.assertTrue(port.closed)

    def test_actual_write_requires_final_ack(self):
        port = Port(final=b'')
        with self.assertRaisesRegex(SystemExit, 'NOT confirmed'):
            self.run_update(port)
        self.assertEqual(port.writes[0], b'\n~U2,0\n')
        self.assertTrue(port.closed)

    def test_backup_integrity_and_partition_layout(self):
        with tempfile.TemporaryDirectory() as d:
            root = pathlib.Path(d)
            backup = root / 'backup.bin'
            partitions = root / 'partitions.bin'
            layout = table(0x7000)
            data = bytearray(b'\xff' * dp666.SIZE)
            data[0x1000] = data[0x10000] = 0xe9
            data[0x8000:0x8000 + len(layout)] = layout
            backup.write_bytes(data)
            backup.with_suffix('.json').write_text(json.dumps({
                'mac': '00:11:22:33:44:55', 'sha256': hashlib.sha256(data).hexdigest()}))
            partitions.write_bytes(layout)
            with contextlib.redirect_stdout(io.StringIO()):
                dp666.update_backup(backup, partitions)
            partitions.write_bytes(table(0x4000))
            with self.assertRaisesRegex(ValueError, 'Partition layout'):
                dp666.update_backup(backup, partitions)
            backup.write_bytes(data[:-1] + b'\x00')
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                dp666.update_backup(backup, partitions)

    def test_failed_sector_never_sends_finish_or_first_sector(self):
        port = Port(sector=b'C')
        with self.assertRaises(SystemExit):
            self.run_update(port)
        self.assertEqual(len(port.writes), 9)
        self.assertNotIn(b'\x5a', port.writes)
        self.assertTrue(all(struct.unpack('<H', p[1:3])[0] == 1 for p in port.writes[1:]))
        self.assertTrue(port.closed)


if __name__ == '__main__':
    unittest.main()
