#include "tft_panel.h"
#include <esp_rom_crc.h>

#define GLYPH_ROOM 1024                                             // As ROOM in tools/pack_fonts.py
#define MOST_GLYPHS 704                                             // Of the packed fonts

// The fonts as tools/pack_fonts.py makes them. TFT_eSPI makes tables with the sizes of all characters in RAM, 8.4 kB for a font. Here
// they are in the flash already, in the same form, and the library only gets to know where
struct Font {
  uint16_t count, ascent, descent, maxDescent, packed, unused;
  uint32_t places[];
  const uint16_t *unicode() const { return (const uint16_t *)(places + count); }
  const int16_t *dY() const { return (const int16_t *)(unicode() + count); }
  const uint8_t *height() const { return (const uint8_t *)(dY() + count); }
  const uint8_t *width() const { return height() + count; }
  const uint8_t *advance() const { return width() + count; }
  const int8_t *dX() const { return (const int8_t *)(advance() + count); }
  const uint8_t *odds() const { return (const uint8_t *)(dX() + count); }
};

static uint8_t pixels[GLYPH_ROOM];                                  // Of the character that is drawn
static const uint32_t allThere[MOST_GLYPHS] PROGMEM = {0};          // Where the library finds a character of a packed font in there
static const Font *lastFont = nullptr;                              // The character that is in there
static uint16_t lastIndex;

void LoadSharedFont(TFT_eSPI &target, const uint8_t *array) {
  UnloadSharedFont(target);
  if (array == nullptr) return;
  const Font *font = (const Font *) array;
  if (font->packed && font->count > MOST_GLYPHS) return;
  target.gFont.gArray = font->packed ? pixels : array;
  target.gFont.gCount = font->count;
  target.gFont.ascent = target.gFont.maxAscent = font->ascent;
  target.gFont.descent = font->descent;
  target.gFont.maxDescent = font->maxDescent;
  target.gFont.yAdvance = font->ascent + font->maxDescent;
  target.gFont.spaceWidth = (font->ascent + font->descent) * 2 / 7;
  target.gUnicode = (uint16_t *) font->unicode();                   // The library only reads them
  target.gHeight = (uint8_t *) font->height();
  target.gWidth = (uint8_t *) font->width();
  target.gxAdvance = (uint8_t *) font->advance();
  target.gdY = (int16_t *) font->dY();
  target.gdX = (int8_t *) font->dX();
  target.gBitmap = (uint32_t *) (font->packed ? allThere : font->places);
  target.fontLoaded = true;
#ifdef FONT_FS_AVAILABLE
  target.fs_font = false;                                           // It starts as true and only loadFont() clears it
#endif
}

void UnloadSharedFont(TFT_eSPI &target) {
  target.gUnicode = nullptr;                                        // Nothing to free
  target.gHeight = target.gWidth = target.gxAdvance = nullptr;
  target.gdY = nullptr;
  target.gdX = nullptr;
  target.gBitmap = nullptr;
  target.gFont.gArray = nullptr;
  target.fontLoaded = false;
}

static inline __attribute__((always_inline)) byte Kind(byte v) {
  return v == 0 ? 0 : v == 255 ? 3 : v < 128 ? 1 : 2;
}

static void IRAM_ATTR __attribute__((optimize("O2"))) Unpack(const Font *font, uint32_t index) {
  const uint8_t *odds = font->odds();
  const int h = font->height()[index], w = font->width()[index], size = w * h;
  if (size == 0 || size > (int) sizeof(pixels)) return;
  const uint8_t *in = (const uint8_t *) font + font->places[index];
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

// Where a character stands in the font. Most fonts are in order; the library reads the whole list up to it, out of the flash
static bool FindGlyph(const TFT_eSPI &target, uint16_t code, uint16_t &index) {
  int from = 0, to = target.gFont.gCount;
  while (from < to) {
    const int middle = (from + to) / 2;
    if (target.gUnicode[middle] < code) from = middle + 1; else to = middle;
  }
  if (from < target.gFont.gCount && target.gUnicode[from] == code) {
    index = from;
    return true;
  }
  for (index = 0; index < target.gFont.gCount; index++) if (target.gUnicode[index] == code) return true;    // The Chinese ones are not
  return false;
}

static void UnpackGlyph(const TFT_eSPI &target, uint16_t index) {
  if (target.gFont.gArray != pixels) return;
  const Font *font = (const Font *) ((uintptr_t) target.gUnicode - 4 * target.gFont.gCount - offsetof(Font, places));
  if (font != lastFont || index != lastIndex) Unpack(font, index);
  lastFont = font;
  lastIndex = index;
}

// As the library does it, but what stands side by side in a row goes to the display as one: there every pixel of an edge went with an address of its own
void TFTPanel::drawGlyph(uint16_t code) {
  uint16_t i = 0;
  if (code < 0x21 || !fontLoaded || !FindGlyph(*this, code, i)) {
    TFT_eSPI::drawGlyph(code);
    return;
  }
  UnpackGlyph(*this, i);
  if (_fillbg) {
    TFT_eSPI::drawGlyph(code);
    return;
  }
  const int w = gWidth[i], h = gHeight[i];
  if (textwrapX && cursor_x + w + gdX[i] > width()) {
    cursor_y += gFont.yAdvance;
    cursor_x = 0;
  }
  if (textwrapY && cursor_y + gFont.yAdvance >= height()) cursor_y = 0;
  if (cursor_x == 0) cursor_x -= gdX[i];
  const int left = cursor_x + gdX[i] + _xDatum, top = cursor_y + gFont.maxAscent - gdY[i] + _yDatum;
  const int from = max<int>(0, _vpX - left), to = min<int>(w, _vpW - left);
  if (!_vpOoB && from < to) {
    const uint8_t *p = gFont.gArray + gBitmap[i];
    const uint16_t full = __builtin_bswap16(textcolor);
    uint16_t line[to];
    const bool swap = _swapBytes;
    _swapBytes = false;
    startWrite();
    for (int y = top; y < top + h; y++, p += w) {
      if (y < _vpY || y >= _vpH) continue;
      for (int x = from; x < to; x++) {
        const int start = x;
        for (; x < to && p[x]; x++) line[x] = p[x] == 255 ? full : __builtin_bswap16(alphaBlend(p[x], textcolor, textbgcolor));
        if (x == start) continue;
        setWindow(left + start, y, left + x - 1, y);
        pushPixels(line + start, x - start);
      }
    }
    endWrite();
    _swapBytes = swap;
  }
  cursor_x += gxAdvance[i];
  bg_cursor_x = last_cursor_x = cursor_x;
}

// A character outside of the sprite, or of the part that can be drawn on, only takes its room
void FontSprite::drawGlyph(uint16_t code) {
  uint16_t i = 0;
  const bool found = fontLoaded && code > 0x20 && FindGlyph(*this, code, i);
  if (_created && fontLoaded && !_fillbg && !textwrapY) {
    if (cursor_y >= height()) return;                                                           // Went on to a second line, that is not there
    if (found && (cursor_x != 0 || _vpX > 0) && !(textwrapX && cursor_x + gWidth[i] + gdX[i] > width())
        && (cursor_x + gdX[i] + gWidth[i] <= _vpX || cursor_x + gdX[i] >= _vpW)) {
      cursor_x += gxAdvance[i];
      bg_cursor_x = last_cursor_x = cursor_x;
      return;
    }
  }
  if (code > 0x20 && cursor_x == 0) nudged = true;
  if (!found) {
    TFT_eSprite::drawGlyph(code);
    return;
  }
  UnpackGlyph(*this, i);
  const uint16_t count = gFont.gCount;                                                          // For the library the font starts at this one, so it does not go through the list
  auto shift = [&](int n) {
    gUnicode += n;
    gHeight += n;
    gWidth += n;
    gxAdvance += n;
    gdY += n;
    gdX += n;
    gBitmap += n;
  };
  shift(i);
  gFont.gCount = 1;
  TFT_eSprite::drawGlyph(code);
  shift(-i);
  gFont.gCount = count;
}

uint32_t __attribute__((optimize("O2"))) FontSprite::sum() const {
  uint32_t sum = 0;
  if (_created) for (const uint32_t *p = (const uint32_t *) _img, *end = p + _iwidth * _iheight / 2; p < end; p++) sum = (sum << 5 | sum >> 27) ^ *p;
  return sum;
}

void FontSprite::roll(int n, int visible) {
  const int left = visible - n - rollTail(visible);
  for (int y = 0; y < _iheight; y++) {
    uint16_t *line = _img + y * _iwidth;
    memmove(line, line + n, left * 2);
  }
  setViewport(left, 0, visible - left, _iheight, false);
}

void FontSprite::pushRolled(TFT_eSPI &display, int32_t x, int32_t y, int n, int visible) {
  static const int GAP = 12;                                                                    // A new window takes as long as this many pixels
  const int tail = visible - rollTail(visible);
  const bool swap = display.getSwapBytes();
  display.setSwapBytes(false);
  display.startWrite();
  for (int row = 0; row < _iheight; row++) {
    const uint16_t *line = _img + row * _iwidth;
    int from = -1, to = 0;                                                                      // What has to go, until a gap comes
    for (int i = 0; i <= visible; i++) {
      const bool changed = i < visible && (i < n || i >= tail || line[i] != line[i - n]);       // The one that was here is n to the left now
      if (changed) {
        if (from < 0) from = i;
        to = i + 1;
      } else if (from >= 0 && (i == visible || i - to >= GAP)) {
        display.setWindow(x + from, y + row, x + to - 1, y + row);
        display.pushPixels(line + from, to - from);
        from = -1;
      }
    }
  }
  display.endWrite();
  display.setSwapBytes(swap);
}

uint32_t FontCheck(const uint8_t *array) {
  const Font *font = (const Font *) array;
  uint32_t crc = 0;
  lastFont = nullptr;
  for (uint32_t i = 0; i < font->count; i++) {
    const uint32_t size = font->height()[i] * font->width()[i];
    if (font->packed) Unpack(font, i);
    crc = esp_rom_crc32_le(crc, font->packed ? pixels : array + font->places[i], size);
  }
  return crc;
}

// ---- Packed pictures, made by tools/pack_pictures.py ----
// The pixels from..to of a row
static void IRAM_ATTR __attribute__((optimize("O2"))) UnpackRow(const PackedPicture &picture, int row, int from, int to, uint16_t *line) {
  const uint8_t *run = picture.runs + picture.rows[row];
  for (int x = 0; x < to; run += 2) {
    const int end = min(x + run[0] + 1, to);
    const uint16_t colour = picture.colours[run[1]];
    for (x = max(x, from); x < end; x++) *line++ = colour;
    x = end;
  }
}

void TFTPanel::pushImage(int32_t x, int32_t y, int32_t w, int32_t h, const PackedPicture &picture) {
  if (_vpOoB || w != picture.width || h != picture.height) return;
  x += _xDatum;
  y += _yDatum;
  const int32_t left = max(x, _vpX), top = max(y, _vpY), right = min(x + w, _vpW), bottom = min(y + h, _vpH);
  if (left >= right || top >= bottom) return;
  if (w == 320) pages++;
  uint16_t line[right - left];
  int last = -1;
  startWrite();
  setWindow(left, top, right - 1, bottom - 1);
  for (int32_t row = top - y; row < bottom - y; row++) {
    if (last != picture.rows[row]) UnpackRow(picture, row, left - x, right - x, line);           // Many rows are the same as the one above
    last = picture.rows[row];
    pushPixels(line, right - left);
  }
  endWrite();
}

void FontSprite::pushImage(int32_t x, int32_t y, int32_t w, int32_t h, const PackedPicture &picture) {
  if (!_created || _vpOoB || _bpp != 16 || w != picture.width || h != picture.height) return;
  x += _xDatum;
  y += _yDatum;
  const int32_t left = max(x, _vpX), top = max(y, _vpY), right = min(x + w, _vpW), bottom = min(y + h, _vpH);
  if (left >= right) return;
  for (int32_t to = top; to < bottom; to++) {
    uint16_t *line = _img + left + to * _iwidth;
    UnpackRow(picture, to - y, left - x, right - x, line);
    if (_swapBytes) for (int32_t i = 0; i < right - left; i++) line[i] = __builtin_bswap16(line[i]);
  }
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
