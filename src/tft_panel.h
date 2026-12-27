#ifndef TFT_PANEL_H
#define TFT_PANEL_H
#include <TFT_eSPI.h>

// A picture of tools/pack_pictures.py: every row a list of (length - 1, colour)
struct PackedPicture {
  uint16_t width, height;
  const uint16_t *colours, *rows;
  const uint8_t *runs;
};

// Fonts that stay in the flash, see tft_panel.cpp
void LoadSharedFont(TFT_eSPI &target, const uint8_t *font);
void UnloadSharedFont(TFT_eSPI &target);
void UnpackGlyph(TFT_eSPI &target, uint16_t code);
uint32_t FontCheck(const uint8_t *font);                              // crc32 of all the pixels, as tools/pack_fonts.py prints it

// The sprites of the main screen take their memory from one block that is reserved first thing at the start, where
// there is still room in one piece. When they are all given back that block is free as a whole, which a decoder
// that needs 45 kB in one piece (PNG) can then use; plain calloc() puts the sprites in different corners of the heap
class FontSprite : public TFT_eSprite {
  public:
    using TFT_eSprite::TFT_eSprite;
    void loadFont(const uint8_t *font) { LoadSharedFont(*this, font); }
    void unloadFont() { UnloadSharedFont(*this); }
    void drawGlyph(uint16_t code);
    uint32_t sum() const;                                                                       // Of all the pixels
    void roll(int n, int visible);                                                              // Moves the first columns n to the left; only the part that came in can be drawn on then
    void pushRolled(TFT_eSPI &display, int32_t x, int32_t y, int n, int visible);                                  // To the display, where it stands as it was before roll(): only the pixels that differ
    using TFT_eSprite::pushImage;
    void pushImage(int32_t x, int32_t y, int32_t w, int32_t h, const PackedPicture &picture);
    void *createSpriteArena(int16_t w, int16_t h);                                              // From the block, else from the heap
    void shareSprite(FontSprite &other, int16_t w, int16_t h);                                  // In the memory of a sprite that is never in use at the same moment
    void deleteSprite();
    bool nudged = false;                                                                        // A character stood right at the left edge: the library moves it and what follows a pixel
    static void ArenaInit(size_t bytes);
    static void *ArenaFree(size_t bytes);                                                       // The block when no sprite is in it, else nullptr
  private:
    bool fromArena = false, shared = false;
    int rollTail(int visible) const { return _iwidth - visible >= 32 ? 0 : 32; }               // The library shows a character at the right edge not before it fits
    void Use(uint8_t *memory, int16_t w, int16_t h, size_t size);
};

// The panel size is a runtime setting (Main settings -> Device -> ARS display), so this
// subclass exposes what TFT_eSPI only accepts in its constructor. Standard panels are
// 240 x 320 (landscape at rotation 3 / 1, BGR); the ARS panel is 320 x 240 (landscape
// at rotation 0 / 2, RGB).
class TFTPanel : public TFT_eSPI {
  public:
    using TFT_eSPI::TFT_eSPI;
    void loadFont(const uint8_t *font) { LoadSharedFont(*this, font); }
    void unloadFont() { UnloadSharedFont(*this); }
    void drawGlyph(uint16_t code) override { UnpackGlyph(*this, code); TFT_eSPI::drawGlyph(code); }
    using TFT_eSPI::pushImage;
    uint32_t pages = 0;                                                                         // Counts how often all of the display was drawn over: what is only drawn when it changes has to come again
    void fillScreen(uint32_t color) { pages++; TFT_eSPI::fillScreen(color); }
    void pushImage(int32_t x, int32_t y, int32_t w, int32_t h, const PackedPicture &picture);
    void setPanelSize(int16_t w, int16_t h) {
      _init_width = _width = w;
      _init_height = _height = h;
      resetViewport();
    }
};
#endif
