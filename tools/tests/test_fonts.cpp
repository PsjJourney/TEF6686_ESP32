#include <array>
#include <cstdio>
#include <map>
#include <set>
#include <vector>
#include "tft_panel.h"
#include "FONT16.h"
#include "FONT28.h"
#include "FONT48DEC.h"
#include "FONT16_CHS.h"
#include "FONT28_CHS.h"
#include "FREQFONT.h"

SerialMock Serial;
static std::map<void *, unsigned> allocations;
static std::set<int> failCalls;
static int calls;
static bool noIRAM;

void *heap_caps_malloc(size_t bytes, unsigned caps) {
  ++calls;
  if (failCalls.count(calls) || (noIRAM && (caps & MALLOC_CAP_EXEC))) return nullptr;
  void *p = std::malloc(bytes);
  assert(p);
  assert(allocations.emplace(p, caps).second);
  return p;
}
void heap_caps_free(void *p) {
  if (!p) return;
  assert(allocations.erase(p) == 1); // Detect double frees and freed shared owners.
  std::free(p);
}
// The old preflight would pass even though a later allocation fails.
size_t heap_caps_get_free_size(unsigned) { return 100000; }
size_t heap_caps_get_largest_free_block(unsigned) { return 50000; }
unsigned long millis() { return 10000; }

static void resetAllocator() {
  assert(allocations.empty());
  calls = 0; failCalls.clear(); noIRAM = false;
}
static void unloaded(const TFT_eSPI &font) {
  assert(!font.fontLoaded && !font.gFont.gArray);
  assert(!font.gUnicode && !font.gHeight && !font.gWidth && !font.gxAdvance);
  assert(!font.gdY && !font.gdX && !font.gBitmap);
}
static void complete(const TFT_eSPI &font) {
  assert(font.fontLoaded && font.gFont.gCount && font.gFont.gArray);
#ifdef FONT_FS_AVAILABLE
  assert(!font.fs_font);
#endif
  assert(font.gUnicode && font.gHeight && font.gWidth && font.gxAdvance);
  assert(font.gdY && font.gdX && font.gBitmap);
}

int main() {
  const uint8_t *fonts[] = {FONT16, FONT28, FONT48, FONT16_CHS, FONT28_CHS,
                            FREQFONT0, FREQFONT1, FREQFONT2, FREQFONT3, FREQFONT4};
  // Fail every required allocation, with and without IRAM. Every failure leaves
  // built-in fallback active, frees partial tables, and permits a later retry.
  for (bool iramUnavailable : {false, true}) {
    for (int failure = 1; failure <= (iramUnavailable ? 8 : 7); ++failure) {
      if (iramUnavailable && failure == 1) continue; // Fallback's success case below.
      resetAllocator(); noIRAM = iramUnavailable;
      failCalls.insert(failure);
      if (!iramUnavailable && failure == 1) failCalls.insert(2); // Both bitmap pools fail.
      TFT_eSPI target;
      LoadSharedFont(target, FONT16);
      unloaded(target); assert(allocations.empty());
      failCalls.clear();
      LoadSharedFont(target, FONT16);
      complete(target);
      UnloadSharedFont(target); unloaded(target); assert(allocations.empty());
    }
  }
  // An unavailable word-only pool must fall back to byte-addressable memory.
  resetAllocator(); noIRAM = true;
  TFT_eSPI target;
  LoadSharedFont(target, FONT16);
  complete(target); assert(allocations.at(target.gBitmap) == MALLOC_CAP_8BIT);
  UnloadSharedFont(target);

  // Same-font loads allocate nothing, including the sole-owner case. Sharing,
  // switching and a retained local-name font must leave other users intact.
  resetAllocator();
  TFT_eSPI other, keeper;
  LoadSharedFont(target, FONT16);
  auto *original = target.gUnicode;
  int before = calls;
  for (int i = 0; i < 300; ++i) LoadSharedFont(target, FONT16);
  assert(calls == before && target.gUnicode == original);
  LoadSharedFont(other, FONT16);
  assert(calls == before && other.gUnicode == original);
  UnloadSharedFont(target); complete(other);
  LoadSharedFont(keeper, FONT16_CHS);
  before = calls;
  for (int i = 0; i < 100; ++i) {
    LoadSharedFont(target, FONT16_CHS);
    assert(target.gUnicode == keeper.gUnicode);
    LoadSharedFont(target, FONT16);
    assert(target.gUnicode == other.gUnicode);
  }
  assert(calls == before);
  UnloadSharedFont(keeper); UnloadSharedFont(target); complete(other);
  UnloadSharedFont(other); unloaded(other); assert(allocations.empty());

  // A failed switch from a shared font must not free another sprite's table.
  resetAllocator();
  LoadSharedFont(target, FONT16); LoadSharedFont(other, FONT16);
  original = other.gUnicode;
  const size_t active = allocations.size();
  failCalls.insert(calls + 3);
  LoadSharedFont(target, FONT28);
  unloaded(target); complete(other);
  assert(other.gUnicode == original && allocations.size() == active);
  failCalls.clear(); LoadSharedFont(target, FONT28); complete(target);
  UnloadSharedFont(other); UnloadSharedFont(target); assert(allocations.empty());

  // More simultaneously loaded fonts than cache entries still have safe ownership.
  resetAllocator();
  TFT_eSPI holders[10];
  for (int i = 0; i < 10; ++i) { LoadSharedFont(holders[i], fonts[i]); complete(holders[i]); }
  for (int i = 9; i >= 0; --i) UnloadSharedFont(holders[i]);
  assert(allocations.empty());
  LoadSharedFont(target, nullptr); unloaded(target);
  std::array<uint8_t, 24> invalid{};
  LoadSharedFont(target, invalid.data()); unloaded(target);
  invalid[0] = 1; LoadSharedFont(target, invalid.data()); unloaded(target);

#ifdef COMPARE_LIBRARY
  // Execute the installed library's real loader on every shipped font and compare
  // all glyphs. This catches signed offsets/descenders and shifted bitmap addresses.
  for (const uint8_t *font : fonts) {
    resetAllocator();
    ReferenceFont reference;
    reference.loadFont(font);
    LoadSharedFont(target, font); complete(target);
    const auto &a = target.gFont, &b = reference.gFont;
    assert(a.gArray == b.gArray && a.gCount == b.gCount && a.yAdvance == b.yAdvance);
    assert(a.spaceWidth == b.spaceWidth && a.ascent == b.ascent && a.descent == b.descent);
    assert(a.maxAscent == b.maxAscent && a.maxDescent == b.maxDescent);
    for (uint16_t i = 0; i < a.gCount; ++i) {
      assert(target.gUnicode[i] == reference.gUnicode[i]);
      assert(target.gHeight[i] == reference.gHeight[i] && target.gWidth[i] == reference.gWidth[i]);
      assert(target.gxAdvance[i] == reference.gxAdvance[i]);
      assert(target.gdY[i] == reference.gdY[i] && target.gdX[i] == reference.gdX[i]);
      assert(target.gBitmap[i] == reference.gBitmap[i]);
    }
    reference.unloadFont(); UnloadSharedFont(target); assert(allocations.empty());
  }
  std::puts("All 10 font tables match the installed TFT_eSPI loader");
#endif
  std::puts("Font allocation faults, cleanup, sharing, cache overflow and retries passed");
}
