"""Exercise production merge boundaries with hardware streams/tables stubbed out."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def run_cpp(source):
    with tempfile.TemporaryDirectory() as temp:
        path = Path(temp)
        (path / 'test.cpp').write_text(source)
        subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra',
                        '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                        str(path / 'test.cpp'), '-o', str(path / 'test')], check=True)
        subprocess.run([str(path / 'test')], check=True)


class SuperOmegaMergeTest(unittest.TestCase):
    def test_usb_audio_buffer_after_early_boot_logging(self):
        source = (ROOT / 'TEF6686_ESP32.ino').read_text()
        start = source.index('  AudioLoad();', source.index('void setup()'))
        configure = source[start:source.index('  Serial.setTimeout(', start)]
        run_cpp(r'''
#include <cassert>
#include <cstddef>
bool audioUsb, USBmode, wifi, wifiKept;
void AudioLoad() {}
bool BtMode() { return false; }
struct SerialPort {
  bool running = true; // setup() already started the port for storage diagnostics
  size_t capacity = 0;
  unsigned baud = 115200;
  void end() { running = false; }
  size_t setTxBufferSize(size_t n) {
    if (running) return 0; // HardwareSerial refuses resizing an active UART
    return capacity = n;
  }
  void begin(unsigned n) { running = true; baud = n; }
  void printf(const char *, ...) {}
} Serial;
void configure() {
''' + configure + r'''
}
int main() {
  for (int audio = 0; audio < 2; ++audio) {
    for (int legacy = 0; legacy < 2; ++legacy) {
      Serial = SerialPort{};
      audioUsb = audio;
      USBmode = legacy;
      configure();
      assert(Serial.running);
      assert(Serial.capacity == (audio ? 4096u : 0u));
      assert(Serial.baud == (legacy ? 19200u : 115200u));
    }
  }
}
''')

    def test_local_name_reaches_display(self):
        source = (ROOT / 'src/rds.cpp').read_text()
        start = source.index('      bool push = !screenmute;', source.index('void showPS()'))
        draw = source[start:source.index('      } else if (radio.rds.hasLongPS', start)] + '\n}\n'
        start = source.index('\n      if (push) {', start)
        push = source[start:source.index('\n      }', start)] + '\n}\n'
        run_cpp(r'''
#include <cassert>
#include <string>
unsigned long millis() { return 100; }
bool screenmute = false, advancedRDS = false;
unsigned long localStarted = 0, localFrame = 0;
const char *localName = "上海交通广播";
struct Sprite {
  std::string painted, displayed;
  unsigned pushes = 0;
  void pushSprite(int x, int y) {
    assert(x == 36 && y == 185);
    displayed = painted; ++pushes;
  }
} PSSprite;
void DrawLocalPresetName(const char *text, unsigned long) { PSSprite.painted = text; }
void frame() {
''' + draw + push + r'''
}
int main() {
  frame();
  assert(PSSprite.pushes == 1 && PSSprite.displayed == localName);
  screenmute = true;
  frame();
  assert(PSSprite.pushes == 1);
}
''')

    def test_full_candidate_list_scrolls_without_slicing_utf8(self):
        source = (ROOT / 'TEF6686_ESP32.ino').read_text()
        start = source.index('void DrawLocalPresetName(')
        draw = source[start:source.index('\nvoid GetData()', start)]
        run_cpp(r'''
#include <cassert>
#include <string>
#include <vector>
enum { FONT16_CHS, FONT28_CHS, FONT28, LANGUAGE_CHS };
int language = 0, BackgroundColor = 0, PrimaryColor = 1, PrimaryColorSmooth = 1;
struct Sprite {
  struct Draw { std::string text; int x; };
  std::vector<Draw> drawn;
  int width = 480, font = FONT28;
  void loadFont(int f) { font = f; }
  void fillSprite(int) { drawn.clear(); }
  void setTextColor(int, int, bool) {}
  int textWidth(const char*) { assert(font == FONT16_CHS); return width; }
  void drawString(const char* s, int x, int y) {
    assert(font == FONT16_CHS && y == 7);
    drawn.push_back({s, x});
  }
} PSSprite;
''' + draw + r'''
int main() {
  const char* names = "南京六合综合广播，扬州交通广播，湖州经济广播，绍兴音乐广播，邳州综合广播";
  assert(std::string(names).size() > 64);
  DrawLocalPresetName(names, 0);
  assert(PSSprite.drawn.size() == 1 && PSSprite.drawn[0].x == 0);
  assert(PSSprite.drawn[0].text == names && PSSprite.font == FONT28);
  DrawLocalPresetName(names, 1840);
  assert(PSSprite.drawn.size() == 2 && PSSprite.drawn[0].x < 0 && PSSprite.drawn[1].x > 0);
  for (const auto& d : PSSprite.drawn) assert(d.text == names);
  DrawLocalPresetName(names, 1800 + (480 + 24) * 40);
  assert(PSSprite.drawn.size() == 1 && PSSprite.drawn[0].x == 0);
  PSSprite.width = 120;
  DrawLocalPresetName("短台名", 10000);
  assert(PSSprite.drawn.size() == 1 && PSSprite.drawn[0].x == 0 && PSSprite.drawn[0].text == "短台名");
}
''')

    def test_partial_lines_overflow_and_web_priority(self):
        source = (ROOT / 'src/comms.cpp').read_text()
        kernel = source[source.index('static bool fromNetwork ='):source.index('  if (XDRGTKdata) {')]
        run_cpp(r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
struct Stream {
  std::string input;
  int available() { return input.size(); }
  int read() { char c = input[0]; input.erase(0, 1); return c; }
};
struct String : std::string { using std::string::operator=; };
char buff[48];
bool XDRGTKUSB = true, XDRGTKTCP = true, XDRGTKdata = false;
String _webPendingCmd;
Stream Serial, RemoteClient;
''' + kernel + r'''
}
int main() {
  Serial.input = "T10";
  RemoteClient.input = "T89100\n";
  XDRGTKRoutine();
  assert(XDRGTKdata && fromNetwork && !strcmp(buff, "T89100"));
  XDRGTKdata = false;
  Serial.input += "1100\n";
  XDRGTKRoutine();
  assert(XDRGTKdata && !fromNetwork && !strcmp(buff, "T101100"));
  Serial.input = "~USB\n";
  RemoteClient.input = "T103700\n";
  _webPendingCmd = "~SET rtty_reverse 1";
  XDRGTKdata = false;
  XDRGTKRoutine();
  assert(fromNetwork && !strcmp(buff, "~SET rtty_reverse 1"));
  assert(Serial.input == "~USB\n" && RemoteClient.input == "T103700\n");
  XDRGTKdata = false;
  XDRGTKRoutine();
  assert(XDRGTKdata && !fromNetwork && !strcmp(buff, "~USB"));
  XDRGTKdata = false;
  XDRGTKRoutine();
  assert(XDRGTKdata && fromNetwork && !strcmp(buff, "T103700"));
  LineIn line{};
  Stream stream;
  stream.input = std::string(47, 'a') + "\n";
  assert(LineOf(stream, line) && strlen(buff) == 47);
  stream.input = std::string(48, 'a') + "\nT89100\n";
  assert(LineOf(stream, line) && !strcmp(buff, "T89100"));
  stream.input = std::string(90, 'a');
  assert(!LineOf(stream, line));
  stream.input = "~USB\nT101100\n";
  assert(LineOf(stream, line) && !strcmp(buff, "T101100"));
}
''')

    def test_patch_table_capacity_and_capture_ownership(self):
        header = (ROOT / 'src/Tuner_Interface.h').read_text()
        flags = header[header.index('enum { PATCH_NORMAL'):header.index('bool Tuner_Patch(')]
        source = (ROOT / 'src/Tuner_Interface.cpp').read_text()
        start = source.index('static byte Tuner_Patch_Changes(')
        kernel = source[start:source.index('// One command without any pause', start)]
        tables = sorted(set(re.findall(r'PATCH_CHANGES\((\w+)\)', kernel)))
        # Keep production branch selection, identify each table by its name.
        mocks = '\n'.join('static const char *%s = "%s";' % (t, t) for t in tables)
        start = source.index('bool Tuner_Patch(byte')
        guard = source[start:source.index('  TunerGuard guard;', start)]
        guard += '  (void)fast; return true; }\n'
        tef = (ROOT / 'src/TEF668X.cpp').read_text()
        start = tef.index('static bool ForFM(')
        fm = tef[start:tef.index('static uint16_t tunedAM', start)]
        run_cpp(r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include <initializer_list>
using byte = uint8_t;
struct PatchChanges { const char *name; };
#define PATCH_CHANGES(table) {table}
#define HAS_AIR_BAND
''' + flags + mocks + kernel + guard + fm + r'''
bool contains(PatchChanges *list, byte n, const char *name) {
  for (byte i = 0; i < n; ++i) if (!strcmp(list[i].name, name)) return true;
  return false;
}
int main() {
  assert(ForFM(PATCH_NORMAL) && ForFM(PATCH_POLAR | PATCH_AUDIO) && ForFM(PATCH_SCA));
  assert(!ForFM(PATCH_AUDIO_AM) && !ForFM(PATCH_LIVE));
  assert(!Tuner_Patch(102, PATCH_LIVE | PATCH_AUDIO, false));
  assert(!Tuner_Patch(102, PATCH_LIVE | PATCH_AUDIO_AM, false));
  assert(!Tuner_Patch(205, PATCH_AUDIO, false));
  assert(!Tuner_Patch(205, PATCH_AUDIO_AM, false));
  for (byte version : {byte(102), byte(205)}) {
    for (unsigned variant = 0; variant < 256; ++variant) {
      if (!Tuner_Patch(version, variant, false)) continue;
      for (bool lut : {false, true}) {
        PatchChanges list[10];
        assert(Tuner_Patch_Changes(version, variant, lut, list) <= 10);
      }
    }
  }
  PatchChanges list[10];
  byte n = Tuner_Patch_Changes(102, PATCH_SCA, false, list);
  assert(contains(list, n, "sca102code") && contains(list, n, "scaFir102"));
  assert(!contains(list, n, "audioPatchPolar102"));
  n = Tuner_Patch_Changes(102, PATCH_LIVE, false, list);
  assert(contains(list, n, "liveAm102") && !contains(list, n, "audioPatchAM102"));
  n = Tuner_Patch_Changes(102, PATCH_AUDIO_AM, false, list);
  assert(contains(list, n, "audioPatchAM102") && !contains(list, n, "liveAm102"));
  n = Tuner_Patch_Changes(102, PATCH_NFM | PATCH_AUDIO_AM, false, list);
  assert(contains(list, n, "audioPatchNFM102") && !contains(list, n, "liveNfm102"));
}
''')


if __name__ == '__main__':
    unittest.main()
