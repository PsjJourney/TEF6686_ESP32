"""Exercise the actual shared-font loader with failed/fragmented heap allocations."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
LIBRARY = ROOT / '.pio/libdeps/dp666/TFT_eSPI/Extensions/Smooth_font.cpp'


class FontTest(unittest.TestCase):
    def run_loader(self, compare=False):
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            command = [
                'c++', '-std=c++11', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                '-I', str(ROOT / 'tools/tests/font_mocks'), '-I', str(ROOT / 'src'),
                str(ROOT / 'src/tft_panel.cpp'), str(ROOT / 'tools/tests/test_fonts.cpp'),
            ]
            if compare:
                # Keep the dependency's actual load/unload/read routines; drawing
                # requires a physical display and is outside this host comparison.
                source = LIBRARY.read_text().split('bool TFT_eSPI::getUnicodeIndex(', 1)[0]
                source = source.replace('TFT_eSPI::', 'ReferenceFont::')
                # The dependency's unused-argument self assignments trigger Clang
                # warnings; replace just those no-ops, leaving metric loading intact.
                source = source.replace('fontName = fontName;', '(void)fontName;')
                source = source.replace('flash = flash;', '(void)flash;')
                reference = work / 'reference.cpp'
                reference.write_text('#include "TFT_eSPI.h"\n' + source)
                command += ['-DCOMPARE_LIBRARY', str(reference)]
            else:
                command += ['-DFONT_FS_AVAILABLE']
            executable = work / 'fonts'
            subprocess.run(command + ['-o', str(executable)], check=True)
            subprocess.run([str(executable)], check=True)

    def test_allocation_failures_and_ownership(self):
        self.run_loader()

    @unittest.skipUnless(LIBRARY.exists(), 'dp666 TFT_eSPI dependency not installed')
    def test_metrics_match_installed_library(self):
        self.run_loader(compare=True)


if __name__ == '__main__':
    unittest.main()
