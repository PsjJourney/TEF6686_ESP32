#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

using String = std::string;
constexpr unsigned MALLOC_CAP_8BIT = 1, MALLOC_CAP_EXEC = 2, MALLOC_CAP_32BIT = 4;
constexpr int TFT_BLACK = 0;
void *heap_caps_malloc(size_t, unsigned);
void heap_caps_free(void *);
size_t heap_caps_get_free_size(unsigned);
size_t heap_caps_get_largest_free_block(unsigned);
unsigned long millis();
inline void yield() {}
inline uint8_t pgm_read_byte(const uint8_t *p) { return *p; }
struct SerialMock {
  template<class... T> void printf(const char *, T...) {}
};
extern SerialMock Serial;

class TFT_eSPI {
 public:
  struct fontMetrics {
    const uint8_t *gArray;
    uint16_t gCount, yAdvance, spaceWidth;
    int16_t ascent, descent;
    uint16_t maxAscent, maxDescent;
  } gFont{};
  uint16_t *gUnicode = nullptr;
  uint8_t *gHeight = nullptr, *gWidth = nullptr, *gxAdvance = nullptr;
  int16_t *gdY = nullptr;
  int8_t *gdX = nullptr;
  uint32_t *gBitmap = nullptr;
  bool fontLoaded = false;
#ifdef FONT_FS_AVAILABLE
  bool fs_font = true;
#endif
  // Checked loading must never delegate to the unsafe library allocator.
  void loadFont(const uint8_t *) { assert(false); }
  void unloadFont() {
    heap_caps_free(gUnicode); heap_caps_free(gHeight); heap_caps_free(gWidth);
    heap_caps_free(gxAdvance); heap_caps_free(gdY); heap_caps_free(gdX); heap_caps_free(gBitmap);
    gUnicode = nullptr; gHeight = gWidth = gxAdvance = nullptr;
    gdY = nullptr; gdX = nullptr; gBitmap = nullptr;
    gFont.gArray = nullptr; fontLoaded = false;
  }
  void resetViewport() {}
 protected:
  int16_t _init_width = 0, _width = 0, _init_height = 0, _height = 0;
};

class TFT_eSprite : public TFT_eSPI {
 public:
  explicit TFT_eSprite(TFT_eSPI *) {}
  void *createSprite(int16_t, int16_t) { return nullptr; }
  void deleteSprite() {}
 protected:
  void setViewport(int, int, int, int) {}
  void setPivot(int, int) {}
  bool _created = false, _vpOoB = false;
  int _bpp = 16, _iwidth = 0, _dwidth = 0, _bitwidth = 0, _iheight = 0, _dheight = 0;
  int cursor_x = 0, cursor_y = 0, _sx = 0, _sy = 0, _sw = 0, _sh = 0, _scolor = 0, rotation = 0;
  uint8_t *_img8 = nullptr, *_img8_1 = nullptr, *_img8_2 = nullptr, *_img4 = nullptr;
  uint16_t *_img = nullptr;
};

// Used only to compile the installed TFT_eSPI load/unload routines as a reference.
class ReferenceFont : public TFT_eSPI {
 public:
  void loadFont(const uint8_t *);
  void loadFont(String, bool);
  void unloadFont();
 private:
  void loadMetrics();
  uint32_t readInt32();
  uint8_t *fontPtr = nullptr;
};
