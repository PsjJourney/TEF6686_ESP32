#include "tft_panel.h"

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

static void AttachFont(TFT_eSPI &target, const SharedFont &entry) {
  target.gFont = entry.metrics;
  target.gUnicode = entry.unicode;
  target.gHeight = entry.height;
  target.gWidth = entry.width;
  target.gxAdvance = entry.advance;
  target.gdY = entry.dY;
  target.gdX = entry.dX;
  target.gBitmap = entry.bitmap;
#ifdef FONT_FS_AVAILABLE
  target.fs_font = false;
#endif
  target.fontLoaded = true;                                         // Publish only a complete table.
}

static uint32_t FontWord(const uint8_t *p) {
  return uint32_t(pgm_read_byte(p)) << 24 | uint32_t(pgm_read_byte(p + 1)) << 16 |
         uint32_t(pgm_read_byte(p + 2)) << 8 | uint32_t(pgm_read_byte(p + 3));
}

static void FreeFont(const SharedFont &entry) {
  heap_caps_free(entry.unicode);
  heap_caps_free(entry.height);
  heap_caps_free(entry.width);
  heap_caps_free(entry.advance);
  heap_caps_free(entry.dY);
  heap_caps_free(entry.dX);
  heap_caps_free(entry.bitmap);
}

static void FontAllocationFailed(uint32_t count) {
  static bool reported = false;
  static unsigned long lastReport = 0;
  if (reported && millis() - lastReport < 5000) return;
  reported = true;
  lastReport = millis();
  Serial.printf("[font] allocation failed glyphs=%lu free8=%u largest8=%u; using built-in font\n",
                (unsigned long)count, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

void LoadSharedFont(TFT_eSPI &target, const uint8_t *font) {
  if (font == nullptr) return;
  if (target.fontLoaded && target.gFont.gArray == font) return;
  if (target.fontLoaded) UnloadSharedFont(target);

  SharedFont *slot = nullptr;
  for (SharedFont &entry : shared) {
    if (entry.users && entry.font == font) {
      AttachFont(target, entry);
      entry.users++;
      return;
    }
    if (!entry.users) slot = &entry;
  }

  // TFT_eSPI::loadMetrics() dereferences all seven malloc results without checking.
  // Free/large-block estimates cannot reserve memory against Wi-Fi allocations or
  // fragmentation. Load our compiled VLW arrays here and check the actual pointers.
  const uint32_t count = FontWord(font);
  if (!count || count > UINT16_MAX) return;
  SharedFont fresh{};
  fresh.font = font;
  fresh.users = 1;
  // These offsets are only accessed as whole words. Use IRAM first, avoiding the
  // temporary 8-bit allocation that the old load-then-relocate path required.
  fresh.bitmap = (uint32_t *)heap_caps_malloc(count * 4, MALLOC_CAP_EXEC | MALLOC_CAP_32BIT);
  if (!fresh.bitmap) fresh.bitmap = (uint32_t *)heap_caps_malloc(count * 4, MALLOC_CAP_8BIT);
  fresh.unicode = (uint16_t *)heap_caps_malloc(count * 2, MALLOC_CAP_8BIT);
  fresh.height = (uint8_t *)heap_caps_malloc(count, MALLOC_CAP_8BIT);
  fresh.width = (uint8_t *)heap_caps_malloc(count, MALLOC_CAP_8BIT);
  fresh.advance = (uint8_t *)heap_caps_malloc(count, MALLOC_CAP_8BIT);
  fresh.dY = (int16_t *)heap_caps_malloc(count * 2, MALLOC_CAP_8BIT);
  fresh.dX = (int8_t *)heap_caps_malloc(count, MALLOC_CAP_8BIT);
  if (!fresh.bitmap || !fresh.unicode || !fresh.height || !fresh.width || !fresh.advance || !fresh.dY || !fresh.dX) {
    FreeFont(fresh);
    FontAllocationFailed(count);
    return;                                                        // fontLoaded stays false: built-in text fallback.
  }

  auto &metrics = fresh.metrics;
  metrics.gArray = font;
  metrics.gCount = count;
  metrics.ascent = FontWord(font + 16);
  metrics.descent = FontWord(font + 20);
  metrics.maxAscent = metrics.ascent;
  metrics.maxDescent = metrics.descent;
  uint32_t bitmap = 24 + count * 28;
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t *glyph = font + 24 + i * 28;
    fresh.unicode[i] = FontWord(glyph);
    fresh.height[i] = FontWord(glyph + 4);
    fresh.width[i] = FontWord(glyph + 8);
    fresh.advance[i] = FontWord(glyph + 12);
    fresh.dY[i] = FontWord(glyph + 16);
    fresh.dX[i] = FontWord(glyph + 20);
    // Match TFT_eSPI's descent/space metrics, including its excluded code points.
    const int descent = int(fresh.height[i]) - fresh.dY[i];
    const uint16_t code = fresh.unicode[i];
    if (descent > metrics.maxDescent && ((code > 0x20 && code < 0xA0 && code != 0x7F) || code > 0xFF))
      metrics.maxDescent = descent;
    fresh.bitmap[i] = bitmap;
    bitmap += uint32_t(fresh.width[i]) * fresh.height[i];
    yield();
  }
  metrics.yAdvance = metrics.maxAscent + metrics.maxDescent;
  metrics.spaceWidth = (metrics.ascent + metrics.descent) * 2 / 7;
  if (slot) *slot = fresh;
  AttachFont(target, fresh);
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
  _iwidth = _dwidth = _bitwidth = w;                                                            // As TFT_eSprite::createSprite() does it
  _iheight = _dheight = h;
  cursor_x = 0;
  cursor_y = 0;
  _sx = 0;
  _sy = 0;
  _sw = w;
  _sh = h;
  _scolor = TFT_BLACK;
  _img8 = arenaBase + arenaUsed;
  memset(_img8, 0, size);
  arenaUsed += size;
  arenaLive++;
  _img8_1 = _img8;
  _img8_2 = _img8;
  _img = (uint16_t *) _img8;
  _img4 = _img8;
  _created = true;
  fromArena = true;
  rotation = 0;
  setViewport(0, 0, _dwidth, _dheight);
  setPivot(_iwidth / 2, _iheight / 2);
  return _img8_1;
}

void FontSprite::deleteSprite() {
  if (!(_created && fromArena)) {
    TFT_eSprite::deleteSprite();
    return;
  }
  fromArena = false;
  _img8 = nullptr;
  _created = false;
  _vpOoB = true;
  if (--arenaLive == 0) arenaUsed = 0;                                                          // All back: the block is free as a whole
}
