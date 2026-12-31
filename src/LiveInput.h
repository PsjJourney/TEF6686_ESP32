#pragma once
#include "LiveScope.h"

namespace LiveRF {

// Only a source that acquires RF data without altering reception may attach.
// A new dial or demodulator invalidates partially acquired frames.
struct Input {
  virtual bool begin(uint8_t chip, uint8_t band, uint8_t mode) = 0;
  virtual bool poll(int32_t dialHz, Block &frame) = 0;
  virtual void end() = 0;
};
void attach(Input *source);

} // namespace LiveRF
