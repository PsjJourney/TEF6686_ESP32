#include "LiveInput.h"
#include "TEF668X.h"
#include "constants.h"
#include <string.h>
#include "LiveLocate.h"

extern bool LiveReadFour(uint16_t address, int16_t *values, bool v205);
extern uint32_t LiveGeneration();
extern bool LiveSsbPatch();
extern bool LiveRate205(uint16_t speed);
extern int32_t LiveCenterHz();
extern bool LiveVariant(bool nfm);
extern byte TEF;
extern byte &Demod();
extern byte band;
extern volatile int rotary;

namespace {
constexpr uint16_t left = 0x1ee4, ptr = 0x1ee2, first = 0x1ef0;
constexpr uint16_t gain205 = 0x0ece, vector205 = 0x1923, reader205 = 0x63a7;
constexpr uint16_t iCell205 = 0x1ede, qCell205 = 0x1edf;
uint32_t pointers = 0;
bool matches(uint16_t a, uint16_t v) {
  uint16_t r;
  return Tuner_Read_Memory_Now(a,r) && r == v;
}
bool put(uint16_t a, uint16_t v) {
  Tuner_Write_Memory(a,v);
  return matches(a,v);
}
bool restoreWord(uint16_t a, uint16_t v) {
  return put(a,v) || put(a,v) || put(a,v);
}
class RadioInput : public LiveRF::Input {
  // The DSP stops after 128 pairs. Only yield while copying this frozen
  // buffer. Never expose its partially updated contents to the display.
  static constexpr unsigned groups = 64, slice = 8;
  static_assert(groups % slice == 0, "read whole I/Q slices");
  static constexpr uint32_t periodMs = 45;
  int16_t samples[groups * 4];
  unsigned copied = 0;
  bool paused = false, varied = false;
  int32_t center = 0;
  uint16_t rate = 0;
  byte captureBand = 0, captureMode = 0;
  uint32_t started = 0, next = 0;

  void resetRead() {
    copied = 0;
    paused = varied = false;
    center = 0;
    rate = 0;
    captureBand = captureMode = 0;
    started = next = 0;
  }

public:
  int error = 0;
  unsigned frames = 0;
  bool nfm = false, armed = false, failed = false;
  bool v205 = false, vectorSaved = false, gainSaved = false;
  uint32_t generation = 0;
  uint16_t slot = 0, inactive = 0, tap = 0, clockCell = 0, oldVector = 0;

  bool samePatch() const {
    return generation == LiveGeneration() && LiveVariant(nfm);
  }
  bool checkBurst205() {
    // Verify the V205 four-word reader at its actual destination. No tap
    // runs during this test. Restore the old command vector on every exit.
    if (!Tuner_Read_Memory_Now(vector205,oldVector)) return false;
    vectorSaved = oldVector != reader205;
    if (vectorSaved && !put(vector205,reader205)) return false;
    const uint16_t pattern[] = {0x2aa5, 0xe315, 0x649c, 0x89be};
    int16_t actual[4];
    for (int i=0;i<4;++i) Tuner_Write_Memory(first+i,pattern[i]);
    if (!LiveReadFour(first,actual,true)) return false;
    for (int i=0;i<4;++i) if (uint16_t(actual[i])!=pattern[i]) return false;
    return true;
  }
  bool startCheck() {
    uint16_t speed;
    if (!Tuner_Read_Memory_Now(clockCell,speed) || (speed!=0x4839 && speed!=0x4b00)) return fail(8);
    if (!matches(slot,inactive)) return fail(2);
    uint16_t a,b;
    if (v205) {
      // Probe the decimator state without writing to it. Never reuse the
      // V102 addresses or read via an unconstrained pointer from the host.
      if (!matches(gain205,LiveSsbPatch() ? tap : inactive)) return fail(18);
      if (!LiveLocate205(a,b)) {
        delay(12);
        if (!LiveLocate205(a,b)) return fail(16);
      }
      pointers = (uint32_t(a)<<16) | b;
      if (!put(iCell205,a) || !put(qCell205,b)) return fail(3);
      if (!checkBurst205()) return fail(17);
    } else {
      if (!Tuner_Read_Memory_Now(0x566,a) || (a&0xfff0)!=0x2230 ||
          !Tuner_Read_Memory_Now(0x56e,b) || (b&0xfff0)!=0x22b0) return fail(4);
    }
    if (!put(left,0) || !put(ptr,0) || !put(first-1,0x2E61) ||
        !put(first+256,0x52B3) || !put(first+4,0x0321)) return fail(3);
    if (v205 && LiveSsbPatch()) {
      // Slot 49 chains to the exact same SSB gain routine as slot 46.
      gainSaved = true;
      if (!put(gain205,inactive)) return fail(18);
    }
    armed = true;
    if (!put(slot,tap)) return fail(5);
    // A two-pair trial must stop at zero, with neither guard touched.
    Tuner_Write_Memory(left,2);
    delay(2);
    if (!complete() || !matches(first+4,0x0321)) return fail(6);
    if (v205 && (!put(ptr,0) || !LiveRate205(speed) || !complete())) return fail(19);
    return true;
  }
  bool begin(uint8_t chip, uint8_t which, uint8_t mode) override {
    if (armed || vectorSaved || gainSaved) end();
    resetRead();
    failed = false;
    error = 0;
    captureBand = which;
    captureMode = mode;
    next = millis();
    nfm = mode == DEMOD_NFM;
    v205 = chip == 205;
    pointers = 0;
    generation = LiveGeneration();
    slot = 0x0EA0 + (v205 ? 49 : nfm ? 33 : 36);
    inactive = v205 ? 0xdfff : 0x3fff;
    tap = v205 ? 0x824b : 0x4215;
    clockCell = v205 ? 0x0ca6 : 0x0bf8;
    if (chip != TEF || (!v205 && chip != 102) || which <= BAND_GAP || mode == DEMOD_WFM || !LiveVariant(nfm)) return fail(1);
    return startCheck();
  }
  bool complete() {
    return matches(left,0) && matches(ptr,first+2) &&
           matches(first-1,0x2E61) && matches(first+256,0x52B3);
  }
  void end() override {
    resetRead();
    if (samePatch()) {
      bool stopped = true;
      if (armed) {
        Tuner_Write_Memory(left,0);
        stopped = restoreWord(slot,inactive);
        if (!stopped) error = 13;
      }
      if (gainSaved && stopped && !restoreWord(gain205,tap)) error = 13;
      if (vectorSaved && !restoreWord(vector205,oldVector)) error = 13;
    }
    armed = vectorSaved = gainSaved = false;
    slot = 0;
    nfm = false;
  }
  bool fail(int code) {
    error = code;
    failed = true;
    end();
    return false;
  }
  bool poll(int32_t dialHz, LiveRF::Block &b) override {
    if (failed || !armed) return false;
    const uint32_t now = millis();
    const int32_t current = LiveCenterHz();
    if (!paused && current == center && (int32_t)(now-next)<0) return false;
    if (!samePatch() || band != captureBand || Demod() != captureMode) return fail(7);
    uint16_t speed;
    if (!Tuner_Read_Memory_Now(clockCell,speed) || (speed!=0x4839 && speed!=0x4b00)) return fail(8);
    if (!matches(slot,tap)) return fail(9);
    if (v205 && (!matches(iCell205,pointers>>16) || !matches(qCell205,uint16_t(pointers))
                 || !matches(vector205,reader205))) return fail(17);
    const bool yielded = paused;
    paused = false;
    // A fine step that only changes the BFO leaves the RF samples valid.
    // After a real retune or a long pause, replace the entire old capture.
    if (yielded && current == center && rate == speed && now-started <= 3*periodMs) {
      if (!complete()) return fail(10);
    } else {
      if (!matches(left,0) || !put(ptr,0)) return fail(9);
      started = now;
      next = now + periodMs;
      center = current;
      rate = speed;
      copied = 0;
      varied = false;
      Tuner_Write_Memory(left,128);
      delay(4);
      if (!complete()) return fail(10);
    }
    while (copied < groups) {
      // At most one yield per delivery, even if the next call needs a
      // fresh capture. Finish the last ~4 ms rather than losing a frame.
      if (!yielded && rotary && groups-copied > slice) {
        paused = true;
        return false;
      }
      const unsigned stop = copied + slice;
      for (; copied < stop; ++copied) {
        int16_t pair[4];
        if (!LiveReadFour(first+copied*4,pair,v205)) return fail(11);
        const unsigned index = 4*(groups-1-copied);
        samples[index] = pair[2]; samples[index+1] = pair[3];
        samples[index+2] = pair[0]; samples[index+3] = pair[1];
        if (pair[0]!=pair[2] || pair[1]!=pair[3]) varied=true;
      }
    }
    if (!varied) { error=12; return false; }
    if (center != LiveCenterHz() || band != captureBand || Demod() != captureMode) return false;
    memcpy(b.iq, samples, sizeof(samples));
    b.centerHz = center;
    b.dialHz = dialHz;
    b.twiceRate = rate == 0x4b00 ? 84375 : 81250;
    b.inverted = b.centerHz >= 2300000;
    b.halfBlock = true;
    ++frames;
    error = 0;
    return true;
  }
};
RadioInput radioInput;
}

LiveRF::Input *LiveReceiver() { return &radioInput; }
int LiveError() { return radioInput.error; }
unsigned LiveFrames() { return radioInput.frames; }
uint32_t LivePointers() { return pointers; }
