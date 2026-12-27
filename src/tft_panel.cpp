#include "tft_panel.h"
#include "room.h"
#include <esp_rom_crc.h>

#define GLYPH_ROOM 1024                                             // At least the "largest" that tools/pack_fonts.py prints

// TFT_eSPI keeps a table with the sizes of every glyph in RAM for each font it loads, 8.4 kB for the
// normal fonts, and every sprite loads its own. With Wi-Fi on there is no room for that. Here the
// display and the sprites that use the same font share one table; the last one to let go frees it.

struct SharedFont {
  const uint8_t *font;
  uint8_t users;
  TFT_eSPI::fontMetrics metrics;
  uint16_t *unicode;
  uint8_t *height, *width, *advance;
  int16_t *dY;
  int8_t *dX;
  uint32_t *bitmap;
};

static SharedFont shared[6];

void LoadSharedFont(TFT_eSPI &target, const uint8_t *font) {
  if (font == nullptr) return;
  if (target.fontLoaded) UnloadSharedFont(target);

  SharedFont *slot = nullptr;
  for (SharedFont &entry : shared) {
    if (entry.users && entry.font == font) {
      target.gFont = entry.metrics;
      target.gUnicode = entry.unicode;
      target.gHeight = entry.height;
      target.gWidth = entry.width;
      target.gxAdvance = entry.advance;
      target.gdY = entry.dY;
      target.gdX = entry.dX;
      target.gBitmap = entry.bitmap;
      target.fontLoaded = true;
#ifdef FONT_FS_AVAILABLE
      target.fs_font = false;                                       // It starts as true and only loadFont() clears it
#endif
      entry.users++;
      return;
    }
    if (!entry.users) slot = &entry;
  }

  // The library does not check if it gets its memory. A text in the small built-in font is better than a restart
  uint32_t count = font[2] << 8 | font[3];
  MakeRoom(count * 12 + 2048);
  if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < count * 4 || heap_caps_get_free_size(MALLOC_CAP_8BIT) < count * 12 + 512) return;

  target.loadFont(font);
  // The places of the bitmaps are whole words, so they can live in the memory that only takes those (see rft.cpp)
  uint32_t *places = target.gBitmap ? (uint32_t *)heap_caps_malloc(count * 4, MALLOC_CAP_EXEC | MALLOC_CAP_32BIT) : nullptr;
  if (places) {
    for (uint32_t i = 0; i < count; i++) places[i] = target.gBitmap[i];
    free(target.gBitmap);
    target.gBitmap = places;
  }
  if (slot) *slot = {font, 1, target.gFont, target.gUnicode, target.gHeight, target.gWidth, target.gxAdvance, target.gdY, target.gdX, target.gBitmap};
}

void UnloadSharedFont(TFT_eSPI &target) {
  for (SharedFont &entry : shared) {
    if (!entry.users || entry.unicode != target.gUnicode) continue;
    if (--entry.users) {                                            // Still in use: only let go of it
      target.gUnicode = nullptr;
      target.gHeight = target.gWidth = target.gxAdvance = nullptr;
      target.gdY = nullptr;
      target.gdX = nullptr;
      target.gBitmap = nullptr;
    }
    break;
  }
  target.unloadFont();
}

// ---- Packed fonts, made by tools/pack_fonts.py ----
static uint8_t pixels[GLYPH_ROOM];                                  // Of the character that is drawn

static const uint8_t *lastFont = nullptr;                            // The character that is in there
static uint16_t lastIndex;

static inline __attribute__((always_inline)) byte Kind(byte v) {
  return v == 0 ? 0 : v == 255 ? 3 : v < 128 ? 1 : 2;
}

static void IRAM_ATTR __attribute__((optimize("O2"))) Unpack(const uint8_t *font, uint32_t index) {
  const uint32_t count = font[2] << 8 | font[3];
  const uint8_t *head = font + 24 + 28 * index, *odds = font + 24 + 28 * count;
  const int h = head[7], w = head[11], size = w * h;
  if (size == 0 || size > (int) sizeof(pixels)) return;
  const uint8_t *in = font + (head[24] << 24 | head[25] << 16 | head[26] << 8 | head[27]);
  uint32_t lo = 0, hi = 0xFFFFFFFF, now = in[0] << 24 | in[1] << 16 | in[2] << 8 | in[3];
  in += 4;
  auto ask = [&](uint32_t cell) -> bool {
    const uint32_t mid = lo + ((hi - lo) >> 8) * odds[cell];
    const bool yes = now <= mid;
    if (yes) hi = mid; else lo = mid + 1;
    while (((lo ^ hi) >> 24) == 0) {
      lo <<= 8;
      hi = hi << 8 | 255;
      now = now << 8 | *in++;
    }
    return yes;
  };
  uint8_t *p = pixels;
  for (int y = 0; y < h; y++) {
    uint32_t left = 0, corner = 0, up = y ? Kind(p[-w]) : 0;
    for (int x = 0; x < w; x++, p++) {
      const uint32_t next = y && x + 1 < w ? Kind(p[1 - w]) : 0, near = left | up << 2 | corner << 4 | next << 6;
      if (ask(near)) *p = 0;
      else if (ask(256 + near)) *p = 255;
      else {
        uint32_t v = 1;
        for (int n = 7; n >= 0; n--) v = v * 2 + ask(n > 3 ? 512 + (near & 15) * 16 + v : 768 + n);
        *p = v;
      }
      left = Kind(*p);
      corner = up;
      up = next;
    }
  }
}

void UnpackGlyph(TFT_eSPI &target, uint16_t code) {
  const uint8_t *font = target.gFont.gArray;
  uint16_t index = 0;
  if (!target.fontLoaded || !target.gBitmap || !font || font[7] != 12 || !target.getUnicodeIndex(code, &index)) return;
  if (font != lastFont || index != lastIndex) Unpack(font, index);
  lastFont = font;
  lastIndex = index;
  target.gBitmap[index] = (uint32_t) pixels - (uint32_t) font;      // Where the library looks
}

uint32_t FontCheck(const uint8_t *font) {
  uint32_t crc = 0;
  lastFont = nullptr;
  for (uint32_t i = 0; i < (uint32_t) (font[2] << 8 | font[3]); i++) {
    const uint8_t *head = font + 24 + 28 * i;
    Unpack(font, i);
    crc = esp_rom_crc32_le(crc, pixels, head[7] * head[11]);
  }
  return crc;
}

// ---- The block of the main screen sprites ----
static uint8_t *arenaBase = nullptr;
static size_t arenaSize = 0, arenaUsed = 0;
static int arenaLive = 0;

void FontSprite::ArenaInit(size_t bytes) {
  if (arenaBase) return;
  arenaBase = (uint8_t *) heap_caps_malloc(bytes, MALLOC_CAP_8BIT);
  arenaSize = arenaBase ? bytes : 0;
}

void *FontSprite::ArenaFree(size_t bytes) {
  return (arenaBase && arenaLive == 0 && bytes <= arenaSize) ? arenaBase : nullptr;
}

void *FontSprite::createSpriteArena(int16_t w, int16_t h) {
  if (_created) return _img8_1;
  const size_t size = (((size_t) w * h * 2 + 2) + 3) & ~(size_t) 3;
  if (_bpp != 16 || w < 1 || h < 1 || !arenaBase || arenaUsed + size > arenaSize) return createSprite(w, h);
  Use(arenaBase + arenaUsed, w, h, size);
  arenaUsed += size;
  arenaLive++;
  fromArena = true;
  return _img8_1;
}

void FontSprite::shareSprite(FontSprite &other, int16_t w, int16_t h) {
  if (_created) return;
  if (!other._created || _bpp != 16 || other._bpp != 16 || w * h > other._iwidth * other._iheight) {
    createSprite(w, h);
    return;
  }
  Use(other._img8, w, h, (size_t) w * h * 2);
  shared = true;
}

void FontSprite::Use(uint8_t *memory, int16_t w, int16_t h, size_t size) {
  _iwidth = _dwidth = _bitwidth = w;                                                            // As TFT_eSprite::createSprite() does it
  _iheight = _dheight = h;
  cursor_x = 0;
  cursor_y = 0;
  _sx = 0;
  _sy = 0;
  _sw = w;
  _sh = h;
  _scolor = TFT_BLACK;
  _img8 = memory;
  memset(_img8, 0, size);
  _img8_1 = _img8;
  _img8_2 = _img8;
  _img = (uint16_t *) _img8;
  _img4 = _img8;
  _created = true;
  rotation = 0;
  setViewport(0, 0, _dwidth, _dheight);
  setPivot(_iwidth / 2, _iheight / 2);
}

void FontSprite::deleteSprite() {
  if (!(_created && (fromArena || shared))) {
    TFT_eSprite::deleteSprite();
    return;
  }
  const bool arena = fromArena;
  fromArena = shared = false;
  _img8 = nullptr;
  _created = false;
  _vpOoB = true;
  if (arena && --arenaLive == 0) arenaUsed = 0;                                                          // All back: the block is free as a whole
}
