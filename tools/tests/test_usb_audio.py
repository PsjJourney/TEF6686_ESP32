"""USB audio handshake portability, without a radio or audio output device."""
import contextlib
import io
import pathlib
import sys
import types
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import dp666_usb


class Port:
    # Deliberately lacks set_buffer_size, as does pyserial's POSIX backend.
    def __init__(self, answer=b'~A\n'):
        self.answer = answer
        self.writes = []
        self.closed = False

    def open(self):
        assert self.dtr is False and self.rts is False
        assert self.baudrate == 115200

    def close(self):
        self.closed = True

    def reset_input_buffer(self):
        pass

    def write(self, data):
        self.writes.append(data)

    def read(self, size):
        return self.answer


class UsbAudioTest(unittest.TestCase):
    def connect(self, port):
        hub = dp666_usb.Hub(types.SimpleNamespace(com='test-port'))
        with patch.dict(sys.modules, {'serial': types.SimpleNamespace(Serial=lambda: port)}):
            return hub.connect(2000000)

    def test_posix_handshake_without_buffer_api(self):
        port = Port()
        self.assertEqual(self.connect(port), (port, True))
        self.assertEqual(port.baudrate, 2000000)
        self.assertEqual(port.writes, [b'\n~A2000000\n', b'x\n'])
        self.assertFalse(port.closed)

    def test_windows_buffer_api_is_preserved(self):
        port = Port()
        port.set_buffer_size = Mock()
        self.assertEqual(self.connect(port), (port, True))
        port.set_buffer_size.assert_called_once_with(rx_size=65536)

    def test_audio_disabled_keeps_control_connection(self):
        port = Port(b'~N\n')
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(self.connect(port), (port, False))
        self.assertEqual(port.baudrate, 115200)
        self.assertFalse(port.closed)

    def test_handshake_failure_releases_port(self):
        port = Port()
        port.read = Mock(side_effect=OSError('device disconnected'))
        with self.assertRaisesRegex(OSError, 'device disconnected'):
            self.connect(port)
        self.assertTrue(port.closed)

    def test_shutdown_stops_output_before_radio(self):
        hub = dp666_usb.Hub(types.SimpleNamespace(port=7373, http=8000, duree=-1))
        output = Mock()
        hub.out = output

        def stop_radio(data):
            self.assertEqual(data, b'X\n~Z\n')
            output.stop.assert_called_once_with()
            output.close.assert_called_once_with()
            self.assertIsNone(hub.out)

        with patch.object(hub, 'open_output'), patch.object(hub, 'serve'), \
                patch.object(hub, 'send', side_effect=stop_radio) as send, \
                patch.object(dp666_usb.threading, 'Thread'), patch.object(dp666_usb.time, 'sleep'), \
                contextlib.redirect_stdout(io.StringIO()):
            hub.run()
        send.assert_called_once_with(b'X\n~Z\n')


if __name__ == '__main__':
    unittest.main()
