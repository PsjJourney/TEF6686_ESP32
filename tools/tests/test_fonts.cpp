#include "TFT_eSPI.h"
#include "pgmspace.h"
#include <cstdio>
using byte = uint8_t;
#define IRAM_ATTR
void UnloadSharedFont(TFT_eSPI &);

static uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t *p, size_t n) {
  crc = ~crc;
  while (n--) {
    crc ^= *p++;
    for (unsigned bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
  }
  return ~crc;
}
#include "font_kernel.inc"
#include "FONT16.h"
#include "FONT28.h"
#include "FONT48DEC.h"
#include "FONT16_CHS.h"
#include "FONT28_CHS.h"
#include "FREQFONT.h"

struct Expected {
  const uint8_t *data;
  unsigned count;
  int ascent, descent, maxDescent;
  uint32_t metrics, pixels;
};
static const Expected expected[] = {
#include "font_reference.inc"
};

static void check(TFT_eSPI &f, const Expected &e) {
  assert(f.fontLoaded && !f.fs_font);
  assert(f.gFont.gCount == e.count && f.gFont.ascent == e.ascent);
  assert(f.gFont.descent == e.descent && f.gFont.maxDescent == e.maxDescent);
  assert(f.gFont.maxAscent == e.ascent && f.gFont.yAdvance == e.ascent + e.maxDescent);
  assert(f.gFont.spaceWidth == (e.ascent + e.descent) * 2 / 7);
  uint32_t crc = 0;
  for (unsigned i = 0; i < e.count; ++i) {
    uint8_t row[] = {uint8_t(f.gUnicode[i]), uint8_t(f.gUnicode[i] >> 8), f.gHeight[i], f.gWidth[i],
      f.gxAdvance[i], uint8_t(f.gdY[i]), uint8_t(uint16_t(f.gdY[i]) >> 8), uint8_t(f.gdX[i])};
    crc = esp_rom_crc32_le(crc, row, sizeof(row));
  }
  assert(crc == e.metrics);
  assert(FontCheck(e.data) == e.pixels);
}

int main() {
  TFT_eSPI displays[10];
  // All ten fonts simultaneously, without heap allocation. Replacing/unloading
  // one must leave every other view intact.
  for (unsigned i = 0; i < 10; ++i) LoadSharedFont(displays[i], expected[i].data);
  for (unsigned i = 0; i < 10; ++i) check(displays[i], expected[i]);
  for (unsigned i = 0; i < 10; ++i) {
    LoadSharedFont(displays[i], expected[(i + 1) % 10].data);
    check(displays[i], expected[(i + 1) % 10]);
    UnloadSharedFont(displays[i]);
    UnloadSharedFont(displays[i]);
    assert(!displays[i].fontLoaded && !displays[i].gUnicode && !displays[i].gBitmap);
    assert(!displays[i].gFont.gArray);
    for (unsigned j = i + 1; j < 10; ++j) check(displays[j], expected[j]);
  }
  TFT_eSPI target;
  LoadSharedFont(target, FONT16);
  LoadSharedFont(target, nullptr);
  assert(!target.fontLoaded);
  alignas(4) uint16_t invalid[] = {MOST_GLYPHS + 1, 13, 4, 4, 1, 0};
  LoadSharedFont(target, FONT16);
  LoadSharedFont(target, reinterpret_cast<const uint8_t *>(invalid));
  assert(!target.fontLoaded && !target.gUnicode);
  std::puts("All 10 packed fonts match pre-merge glyph metrics and pixels; ownership checks passed");
}
