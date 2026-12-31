#pragma once
#include <stdint.h>

// Read-only probe. Call after tuning AM and before enabling the capture hook.
// The AM layout observed in V102 is a hypothesis on V205. Check the live
// pointer tables and the rate of both rings, even at the expected addresses.
namespace LiveLocateDetail {
static inline bool running(uint16_t cell, uint16_t base, unsigned ticks) {
  uint16_t prev = 0;
  uint32_t previousTime = 0;
  unsigned matches = 0, changes = 0;
  for (unsigned i = 0; i <= 8; ++i) {
    // Vary the transaction period so a whole number of laps cannot look
    // like a stopped pointer. FA82 reads are separate, never simultaneous.
    // 0 to 700 us span nearly two laps at both clock rates.
    if (i) delayMicroseconds((i * 300) % 800);
    uint32_t t = micros();
    uint16_t v;
    if (!Tuner_Read_Memory_Now(cell, v) || (v & 0xfff0) != base) return false;
    t += (uint32_t)(micros() - t) / 2;
    if (i) {
      const uint32_t dt = t - previousTime;
      changes += v != prev;
      // 42187.5 and 40625 samples/s = 27/640 and 26/640 samples/us.
      // Allow sample quantisation and I2C timing jitter, ignoring long stalls.
      if (dt && dt <= 4000) {
        const unsigned lap = 16 * 640;
        unsigned err = ((v + 16u - prev) * 640 + lap - dt * ticks % lap) % lap;
        matches += err <= 2 * 640 || err >= lap - 2 * 640;
      }
    }
    prev = v;
    previousTime = t;
  }
  return matches >= 5 && changes >= 3;
}

static inline bool table(uint16_t p, uint16_t &base) {
  uint16_t v;
  if (!Tuner_Read_Memory_Now(p, v)) return false;
  base = v & 0xfff0;
  if ((base & 0xe000) != 0x2000 || base < 0x2030) return false;
  // Two parallel decimator chains. Both end with the same progression
  // of 16-word rings, and a later stage reads back the last ring.
  static const int8_t offset[] = {-6, -4, -3, -2, -1, 11};
  static const uint8_t delta[] = {0x30, 0x20, 0x30, 0x10, 0x20, 0};
  for (unsigned i = 0; i < sizeof(offset); ++i) {
    if (!Tuner_Read_Memory_Now(p + offset[i], v) ||
        (v & 0xfff0) != base - delta[i]) return false;
  }
  return true;
}
} // namespace LiveLocateDetail

static inline bool LiveLocate205(uint16_t &p, uint16_t &q) {
  p = q = 0;
  uint16_t speed, a, b;
  if (!Tuner_Read_Memory_Now(0x0ca6, speed) ||
      (speed != 0x4b00 && speed != 0x4839)) return false;
  // V102 X[0510] and X[0523] both refer to the start of the filter
  // state. The V205 AGC patch puts this region 0x19 words higher.
  if (!Tuner_Read_Memory_Now(0x0529, a) ||
      !Tuner_Read_Memory_Now(0x053c, b)) return false;
  const uint16_t hints[] = {a, b, 0x056c};
  uint16_t found = 0, first = 0;
  for (unsigned i = 0; i < 3; ++i) {
    const uint16_t s = hints[i];
    if (s < 0x0544 || s > 0x05d5 || (i && s == a) || (i == 2 && s == b)) continue;
    const uint16_t candidate = s + 0x13;
    uint16_t ibase, qbase;
    if (!LiveLocateDetail::table(candidate, ibase) ||
        !LiveLocateDetail::table(candidate + 8, qbase) || qbase != ibase + 0x80) continue;
    if (found) return false; // Ambiguous layout.
    found = candidate;
    first = ibase;
  }
  const unsigned ticks = speed == 0x4b00 ? 27 : 26;
  if (!found || !LiveLocateDetail::running(found, first, ticks) ||
      !LiveLocateDetail::running(found + 8, first + 0x80, ticks)) return false;
  p = found;
  q = found + 8;
  return true;
}
