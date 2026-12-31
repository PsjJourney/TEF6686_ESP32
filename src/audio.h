#ifndef AUDIO_H
#define AUDIO_H
#include <Arduino.h>

// Sound of FM out of the tuner over I2C, without a change to the hardware. The patch puts the sound in blocks of
// AUDIO_FRAMES frames in a ring of AUDIO_PLACES; the blocks are read one after the other through the second I2C controller, which
// shares the pins with Wire. Tuner_Lock() pauses it, so RDS and all other commands go first.
static const uint8_t AUDIO_BYTES = 18, AUDIO_FRAMES = 8;            // A block: a word with number and scales, 8 words of samples
// FM comes in blocks of 7 frames with 9 bits, see audio_patch.h. When the reading gets behind, the 9th bits stay in the tuner: AUDIO_SHORT
// is set in the scales then. In the memory every block has 2 bytes more, and the first says which kind it is
static const uint8_t AUDIO_BLOCK = 20, AUDIO_NINE = 7, AUDIO_SHORT = 0x80;
static const uint8_t AUDIO_MONO = 0x88;                             // In place of the scales: AM, 8 samples of 16 bits
static const uint8_t AUDIO_PLACES = 28;                             // Of 9 words in the memory of the tuner
static const uint16_t AUDIO_PORT = 8000;                            // http://<radio>:8000/ gives a WAV that never ends, rtsp:// the same address the sound at once

struct AudioTiming {
  uint16_t low, high;                                               // Of the clock, in 12.5 ns
  uint8_t filter, hold, sample;
  uint16_t period;                                                  // us between two reads
  uint16_t delay;                                                   // Frames between a request and the block
};
struct AudioStats {
  uint32_t ticks, blocks, early, lost, errors, overflow, late, stuck, missed, shorts;
};
extern AudioTiming audioTiming;
extern volatile AudioStats audioStats;
extern volatile uint16_t audioTune[11];
extern bool audioWifi, audioUsb, audioBt;                           // The settings of the menu, one at a time and off at first
extern volatile bool audioBtActive;                                 // The headphone takes the sound

bool AudioBusStart(bool raw = false);                               // raw: every read goes in the ring as it is
void AudioBusStop();
void AudioBusFree();
void AudioBusCatchUp();
void AudioBusWrote(bool write);                                     // A command went out, or an answer came in
uint32_t AudioBusSince();                                           // us since the last read of the sound began
void AudioBusPause();                                               // By Tuner_Lock() and Tuner_Unlock()
void AudioBusResume();
bool AudioBusTransfer(const uint8_t *out, uint8_t n, uint8_t *in, uint8_t m, uint8_t to = 0);   // While paused: writes n or reads m bytes, 30 at most
bool AudioBusActive();
void AudioBusNine(bool on);                                          // The patch with 9 bits, before the start
uint32_t AudioBusWritten();
bool AudioBusRead(uint32_t &position, uint8_t *block);

void AudioLoad();                                                   // The settings, kept apart from the EEPROM so its layout stays
void AudioSave();
// All that the sound keeps, in one piece: the memory of the settings has 378 places, and the EEPROM needs 178 of them for a moment each time it is
// saved. As separate values these took 17, and then nothing could be saved any more
struct SoundStore {
  uint8_t version, output, level, known, haveKey, address[6], key[16], name[32];
};
extern SoundStore soundStore;
void SoundStoreLoad();                                              // Also before setup()
void SoundStoreSave();
bool AudioWanted();                                                 // The patch with the sound is needed
void AudioLoop();                                                   // From the main loop
void AudioUsbCommand(const char *command);                          // A line that starts with ~, without the ~
void AudioUsbCheck();                                               // The program on the PC went away?
bool AudioUsbActive();
bool AudioPull(int16_t *pcm);                                       // 128 frames at 48 kHz, false when they are not there yet
uint8_t AudioOutput();                                              // 0 off, 1 Wi-Fi, 2 USB, 3 Bluetooth
void AudioChoose(uint8_t output);
String AudioText();
#ifdef CONFIG_IDF_TARGET_ESP32
static const uint8_t AUDIO_OUTPUTS = 4;
#else
static const uint8_t AUDIO_OUTPUTS = 1;                              // Only off: the sound drives the I2C controller of the plain ESP32 by itself
#endif
#endif
