#pragma once
// v2.00: 94 one-dB steps. Map boundaries to the 174 pixels available in v3.
static inline int sBoundary(int step) { return (step * 174 + 47) / 94; }
static inline int sPixels(int tenths) {
  const int step=(tenths+200)/10;
  return sBoundary(step<0?0:step>94?94:step);
}
