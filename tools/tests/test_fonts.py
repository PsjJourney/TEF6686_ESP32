"""Check production packed-font loading/decoding against the pre-merge fonts."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class FontTest(unittest.TestCase):
    def test_packed_metrics_pixels_and_ownership(self):
        reference = json.loads((ROOT / 'tools/tests/font_reference.json').read_text())
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            # Compile the actual loader and pixel decoder; exclude only the
            # device-specific rendering and sprite routines below them.
            source = (ROOT / 'src/tft_panel.cpp').read_text()
            kernel = source[source.index('#define GLYPH_ROOM'):source.index('// Where a character stands')]
            start = source.index('uint32_t FontCheck(')
            kernel += source[start:source.index('// ---- Packed pictures', start)]
            fixture = '\n'.join(
                '{%s, %d, %d, %d, %d, %du, %du},' %
                (name, f['count'], f['ascent'], f['descent'], f['maxDescent'], f['metrics_crc'], f['pixels_crc'])
                for name, f in reference.items())
            (work / 'font_kernel.inc').write_text(kernel)
            (work / 'font_reference.inc').write_text(fixture)
            executable = work / 'fonts'
            subprocess.run([
                'c++', '-std=c++11', '-Wall', '-Wextra', '-Werror', '-Wno-unknown-attributes',
                '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-DFONT_FS_AVAILABLE',
                '-I', str(work), '-I', str(ROOT / 'tools/tests/font_mocks'), '-I', str(ROOT / 'src'),
                str(ROOT / 'tools/tests/test_fonts.cpp'), '-o', str(executable),
            ], check=True)
            subprocess.run([str(executable)], check=True)


if __name__ == '__main__':
    unittest.main()
