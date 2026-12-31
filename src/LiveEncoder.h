#pragma once
#include <stdint.h>

namespace LiveRF {

// Step 0 is the normal channel grid (100 Hz in SSB). Each tap cycles
// through it, with the 10 Hz option immediately after 100 Hz in SSB.
// A half-second hold still jumps straight to the default.
inline void selectDigit(uint8_t &step, bool &tenHz, bool sw, bool ssb, bool restore) {
  const uint8_t last = sw ? 4 : 3;
  if (restore || step >= last) {
    step = 0;
    tenHz = false;
  } else if (ssb && step == 0 && !tenHz) {
    tenHz = true;
  } else {
    ++step;
    tenHz = false;
  }
}

// A coarse move on SSB must keep the two lower digits unless we wrap
// or the residual fraction would take the station above the high edge.
inline int keepFraction(int fine, int khz, int high, bool wrapped) {
  return wrapped || khz >= high ? 0 : fine;
}


// Signed totals for the possible dial settings. Determine each click's
// contribution at the time of the interrupt, even while the TFT is busy.
struct EncoderTurn {
  int clicks, swGrid, mwGrid, swTen, swHundred, mwFine;

  int coarseSteps(bool sw, bool manual = false) const {
    return manual ? clicks : sw ? swGrid : mwGrid;
  }

  // Always return whole multiples of the selected 10 or 100 Hz step.
  int fineTicks(bool sw, int base) const {
    if (!sw) return mwFine * base;
    return base == 1 ? swTen : swHundred * 10;
  }

  inline __attribute__((always_inline)) void clear() volatile {
    clicks = 0; swGrid = 0; mwGrid = 0;
    swTen = 0; swHundred = 0; mwFine = 0;
  }
};

class EncoderMotion {
  uint32_t lastMs = 0, previousGap = 0;
  int direction = 0, gain = 0, gridFraction = 0;
  bool pending = false;
  EncoderTurn turn = {};

public:
  // Runs in the encoder ISR. Never infer speed from the display loop.
  // If another screen took the previous clicks, forget its velocity too.
  inline __attribute__((always_inline)) void push(int sign, uint32_t now, bool first) volatile {
    if (first && pending) {
      turn.clear();
      direction = 0;
    }
    const uint32_t gap = now - lastMs;
    // Two short intervals in the same direction to start. Let go of
    // acceleration immediately on a slower click or direction change.
    const uint32_t period = sign != direction ? 76 : gap > previousGap ? gap : previousGap;
    previousGap = sign == direction ? gap : 76;
    const int speed = period >= 76 ? 0 : period <= 12 ? 64 : 76 - int(period);
    // Cubic response in Q8. Limit the rise to 1/16 of the full range per
    // click. No timer-driven movement, floating point or look-up table.
    const int target = (speed * speed * speed) >> 10;
    gain = target < gain + 16 ? target : gain + 16;
    turn.clicks = turn.clicks + sign;
    turn.swTen = turn.swTen + sign * (1 + ((19 * gain + 128) >> 8));       // 10..200 Hz
    turn.swHundred = turn.swHundred + sign * (1 + ((9 * gain + 128) >> 8)); // 100..1000 Hz
    turn.mwFine = turn.mwFine + sign * (1 + ((3 * gain + 128) >> 8));       // 1..4 fine steps

    // Only add whole AM channels, up to 2x on SW and 1.5x on LW/MW.
    // Discard the fractional remainder at normal speeds and on reversal.
    int extraSW = 0, extraMW = 0;
    if (gain <= 32) {
      gridFraction = 0;
    } else {
      const int increment = (gain * gain) >> 8;
      const int sum = gridFraction + increment;
      extraSW = (sum >> 8) - (gridFraction >> 8);
      extraMW = sum >> 9;
      gridFraction = sum & 511;
    }
    turn.swGrid = turn.swGrid + sign * (1 + extraSW);
    turn.mwGrid = turn.mwGrid + sign * (1 + extraMW);
    direction = sign;
    lastMs = now;
    pending = true;
  }

  // Called with interrupts masked. Leave the timing history for the next batch.
  EncoderTurn take() volatile {
    EncoderTurn result = {turn.clicks, turn.swGrid, turn.mwGrid, turn.swTen, turn.swHundred, turn.mwFine};
    turn.clear();
    pending = false;
    return result;
  }
};

// Traverse the fine dial in units of 10 Hz, including both end points.
inline int moveFine(int dial, int low, int high, int ticks, int base, bool &wrapped) {
  dial += ticks;
  if (dial >= low && dial <= high) return dial;
  wrapped = true;
  const int span = high - low + base;
  if (dial > high) return low + ((dial - high - 1) / base * base) % span;
  return high - ((low - dial - 1) / base * base) % span;
}

// Advance the virtual dial only. Per-step arithmetic preserves the region
// grid, the overlap at the bottom of SW and non-grid band edges on wrap.
inline int moveAM(int dial, int low, int high, int steps, int manualStep,
                  int mwHigh, int mwStep, int swStep, bool &wrapped) {
  const int sign = steps > 0 ? 1 : -1;
  for (; steps != 0; steps -= sign) {
    if (manualStep) dial += sign * manualStep;
    else {
      const int step = dial <= mwHigh ? mwStep : swStep;
      dial = sign > 0 ? (dial / step + 1) * step : (dial - 1) / step * step;
    }
    if (dial > high || dial < low) {
      dial = sign > 0 ? low : high;
      wrapped = true;
    }
  }
  return dial;
}

} // namespace LiveRF
