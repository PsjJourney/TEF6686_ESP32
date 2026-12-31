"""Compile the production storage and HTTP handler with fault-injecting host adapters."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class PresetTest(unittest.TestCase):
    def test_persistence_and_http(self):
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            # Substitute only hardware declarations; execute the actual HTTP handler bodies.
            source = (ROOT / 'src/web_presets.cpp').read_text()
            source = source.replace('#include "comms.h"', '#include "web_context.h"')
            source = source.replace('#include "gui.h"', '')
            (work / 'web_presets.cpp').write_text(source)
            executable = work / 'presets'
            subprocess.run([
                'c++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                '-I', str(ROOT / 'tools/tests/preset_mocks'), '-I', str(ROOT / 'src'),
                str(ROOT / 'src/preset_storage.cpp'), str(work / 'web_presets.cpp'),
                str(ROOT / 'tools/tests/test_presets.cpp'), '-o', str(executable),
            ], check=True)
            subprocess.run([str(executable)], check=True)


if __name__ == '__main__':
    unittest.main()
