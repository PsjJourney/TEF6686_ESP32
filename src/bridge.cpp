// Measuring aid: direct access to the tuner over USB, for tools/mesure_son.py. The line "~" starts it and "q" ends it.
//   w<hex>              write                       -> ok | err
//   r<hex>,<n>          write, then read n bytes     -> hex | err
//   n<n>                read only                    -> hex | err
//   c<hz>               I2C clock, 100000 to 1000000 -> ok | err
//   d<hex addr>,<n>     n words of the data memory (hex count), 4 per command  -> hex
//   b<hex>,<n>,<times>  the same write and read again and again -> microseconds, failed, different from the first
//   t<low>,<high>,<filter>,<hold>,<sample>,<period>,<delay>   timing of the sound bus -> ok | err; k keeps it
//   s<blocks>,<raw>,<ms>  reads the sound bus into the memory -> ms blocks ticks early lost errors overflow late
//   g<offset>,<n>       n bytes of what "s" kept     -> hex
#include "bridge.h"
#include <Arduino.h>
#include <Wire.h>
#include "TEF668X.h"
#include "Tuner_Interface.h"
#include "constants.h"
#include "audio.h"

extern bool Data_Accelerator;
extern byte TEF, band;
extern unsigned int frequency;
extern TEF6686 radio;

static const uint8_t MAX_BYTES = 120;                               // The buffer of Wire holds 128

static uint8_t parseHex(const char *&p, uint8_t *out) {
  uint8_t n = 0;
  while (n < MAX_BYTES && isxdigit(p[0]) && isxdigit(p[1])) {
    const char two[] = {p[0], p[1], 0};
    out[n++] = strtoul(two, nullptr, 16);
    p += 2;
  }
  return n;
}

static void printHex(const uint8_t *b, uint8_t n) {
  for (uint8_t i = 0; i < n; i++) Serial.printf("%02X", b[i]);
}

static bool exchange(uint8_t *out, uint8_t len, uint8_t *in, uint8_t n) {
  if (len && !Tuner_WriteBuffer(out, len)) return false;
  return !n || Tuner_ReadBuffer(in, n);
}

void TunerBridge() {
  uint8_t out[MAX_BYTES], in[MAX_BYTES], first[MAX_BYTES];
  uint8_t *kept = nullptr;
  uint32_t keptSize = 0;
  const bool accelerator = Data_Accelerator;
  Tuner_Lock();                                                     // Nothing else talks to the tuner meanwhile
  AudioBusStop();                                                   // The loop starts it again
  Data_Accelerator = true;
  Serial.printf("bridge 1 TEF%u model %04X heap %u\n", TEF, tunerModel, ESP.getFreeHeap());
  for (;;) {
    if (!Serial.available()) {
      delay(1);
      continue;
    }
    String line = Serial.readStringUntil('\n');
    line.trim();
    if (!line.length()) continue;
    const char *p = line.c_str();
    const char what = *p++;
    if (what == 'q') break;

    bool ok = false;
    if (what == 'c') {
      const uint32_t hz = strtoul(p, nullptr, 10);
      ok = hz >= 100000 && hz <= 1000000 && Wire.setClock(hz);
    } else if (what == 'n') {
      const uint32_t n = strtoul(p, nullptr, 10);
      ok = n >= 1 && n <= MAX_BYTES && exchange(nullptr, 0, in, n);
      if (ok) {
        printHex(in, n);
        Serial.println();
        continue;
      }
    } else if (what == 'w' || what == 'r' || what == 'b') {
      const uint8_t len = parseHex(p, out);
      const uint32_t n = *p == ',' ? strtoul(++p, (char **)&p, 10) : 0;
      if (len && n <= MAX_BYTES && (what == 'w' || n)) {
        if (what == 'b') {
          uint32_t times = *p == ',' ? strtoul(++p, nullptr, 10) : 1;   // Not inside constrain(): that macro would move p three times
          times = constrain(times, 1UL, 20000UL);
          uint32_t failed = 0, different = 0;
          exchange(out, len, first, n);
          const uint32_t start = micros();
          for (uint32_t i = 0; i < times; i++) {
            if (!exchange(out, len, in, n)) failed++;
            else if (memcmp(first, in, n)) different++;
          }
          Serial.printf("%u %u %u\n", (unsigned)(micros() - start), (unsigned)failed, (unsigned)different);
          continue;
        }
        ok = exchange(out, len, in, what == 'w' ? 0 : n);
        if (ok && what == 'r') {
          printHex(in, n);
          Serial.println();
          continue;
        }
      }
    } else if (what == 'd') {
      uint16_t address = strtoul(p, (char **)&p, 16);
      uint32_t words = *p == ',' ? strtoul(++p, nullptr, 16) : 0;
      ok = words && words <= 0x10000;
      for (uint32_t i = 0; ok && i < words; i += 4, address += 4) {
        uint8_t cmd[] = {0xFA, 0x81, 0x01, 0x00, (uint8_t)(TEF == 102 ? 0x10 : 0x00), highByte(address), lowByte(address)};
        if (exchange(cmd, sizeof(cmd), in, 8)) printHex(in, 8);
        else Serial.print("----------------");
      }
      if (ok) {
        Serial.println();
        continue;
      }
    }
    else if (what == 't') {
      unsigned v[7];
      ok = sscanf(p, "%u,%u,%u,%u,%u,%u,%u", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6) == 7 && v[0] >= 8 && v[1] >= 4 && v[2] < 8 && v[5] >= 60;
      if (ok) audioTiming = {(uint16_t)v[0], (uint16_t)v[1], (uint8_t)v[2], (uint8_t)v[3], (uint8_t)v[4], (uint16_t)v[5], (uint16_t)v[6]};
    } else if (what == 'o') {                                       // Clock line: 1 pushed, 0 as before
      audioTune[9] = p[0] == '1';
      AudioBusNine(p[0] && p[1] == '1');
      ok = true;
    } else if (what == 'k') {
      ok = true;
    } else if (what == 's') {
      unsigned v[3];
      if (sscanf(p, "%u,%u,%u", v, v + 1, v + 2) == 3 && v[0] && v[0] < 6000) {
        free(kept);
        keptSize = 0;
        kept = (uint8_t *)malloc(v[0] * AUDIO_BYTES + AUDIO_BLOCK);
        if (kept && AudioBusStart(v[1])) {
          uint32_t position = AudioBusWritten();
          AudioBusResume();
          const uint32_t start = millis();
          uint32_t n = 0;
          while (n < v[0] && millis() - start < v[2]) {
            if (AudioBusRead(position, kept + AUDIO_BYTES * n)) n++;
          }
          const uint32_t took = millis() - start;
          AudioBusStop();
          keptSize = n * AUDIO_BYTES;
          Serial.printf("%u %u %u %u %u %u %u %u\n", (unsigned)took, (unsigned)n, (unsigned)audioStats.ticks, (unsigned)audioStats.early,
                        (unsigned)audioStats.lost, (unsigned)audioStats.errors, (unsigned)audioStats.overflow, (unsigned)audioStats.late);
          continue;
        }
      }
    } else if (what == 'g') {
      unsigned offset, n;
      if (sscanf(p, "%u,%u", &offset, &n) == 2 && kept && offset <= keptSize && n <= keptSize - offset) {
        for (uint32_t i = 0; i < n; i++) Serial.printf("%02X", kept[offset + i]);
        Serial.println();
        continue;
      }
    }
    Serial.println(ok ? "ok" : "err");
  }
  free(kept);
  Wire.setClock(400000);
  Data_Accelerator = accelerator;
  Tuner_Unlock();
  radio.forgetPatch();
  if (band == BAND_FM) radio.SetFreq(frequency, radio.getKHz(frequency));
  Serial.println("bye");
}
