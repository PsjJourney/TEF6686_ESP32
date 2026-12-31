#pragma once
#include <stdint.h>

// End is an exclusive x coordinate. Each row can be read independently,
// including for the sprites that only need a small piece of a menu.
struct MenuRun {
  uint16_t end, color;
};

struct MenuImage {
  uint16_t width, height;
  const uint16_t *rows;
  const MenuRun *runs;
};

extern const MenuImage popupbackground, popupbackground_wo;

template<class Surface>
void drawMenuImage(Surface &dst, int x, int y, const MenuImage &img) {
  const int left = x < 0 ? -x : 0;
  const int top = y < 0 ? -y : 0;
  const int w = dst.width() - x;
  const int h = dst.height() - y;
  const int right = w < img.width ? w : img.width;
  const int bottom = h < img.height ? h : img.height;
  if (right <= left || bottom <= top || right - left > 320) return;

  // Same native RGB565 words and swap setting as the uncompressed assets.
  // SPI may fetch a final 32-bit word for a line with an odd pixel count.
  alignas(4) uint16_t line[322];
  line[right - left] = 0;
  for (int row = top; row < bottom; ++row) {
    int col = left;
    for (int i = img.rows[row]; i < img.rows[row + 1] && col < right; ++i) {
      const MenuRun run = img.runs[i];
      const int stop = run.end < right ? run.end : right;
      while (col < stop) {
        line[col - left] = run.color;
        ++col;
      }
    }
    dst.pushImage(x + left, y + row, right - left, 1, line);
  }
}
