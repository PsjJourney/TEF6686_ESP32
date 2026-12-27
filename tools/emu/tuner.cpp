// A tuner in software, for the emulator of Espressif (tools/emu/run.py, env "emu"). Never in the firmware of a radio.
// It answers on the I2C bus like a TEF6686 V102: start-up, quality, RDS as bits, memory. It also counts what the radio asks, and shows where the
// processor spends its time.
#include <Arduino.h>
#include <map>
#include <esp_heap_caps.h>
#include <driver/gptimer.h>
#include "../../src/TEF668X.h"
#include <EEPROM.h>
#include <esp_rom_crc.h>
#include "../../src/usa_stations.h"
#include "../../src/constants.h"
extern byte TEF;

extern TEF6686 radio;
extern int16_t SStatus;
static uint8_t state = 0, last[7];                                   // State of the start, and the command that will be read
static std::map<uint16_t, uint16_t> memory;
static uint32_t patchCrc = 0, patchBytes = 0, tuned = 0, tunes = 0;
static bool patchMode = false;
struct Count { uint32_t n, bytes; };
static std::map<uint32_t, Count> counts;
static uint32_t loops = 0, loopLongest = 0, writes = 0, reads = 0;
static uint64_t rdsRead = 0, rdsStart = 0;

static bool Station() {
  return tuned == 10600 || tuned == 10770 || tuned == 10350 || tuned == 7100 || tuned == 999 || tuned == 162;
}

// ---------------------------------------------------------------- RDS: 0A with the name, 2A with the text, 4A with the clock
static uint32_t Block(uint16_t data, uint16_t offset) {
  uint32_t r = (uint32_t)data << 10;
  for (int i = 25; i >= 10; i--) if (r >> i & 1) r ^= 0x5B9UL << (i - 10);
  return (uint32_t)data << 10 | ((r & 0x3FF) ^ offset);
}

static bool Bit(uint64_t at) {
  static uint32_t group = ~0U, b[4];
  const uint32_t g = at / 104, i = at % 104;
  if (g != group) {
    group = g;
    static const char name[] = "SUPER  Omega FM", text[] = "Emulateur : tout va bien, 1234567890 abcdefghijklmnopqrstuvwxyz";
    const uint16_t pi = 0xF201 + tuned % 7;
    b[0] = Block(pi, 0x0FC);
    if (g % 20 == 19) {
      const uint32_t mjd = 61401, hour = 14, minute = g / 700 % 60;
      b[1] = Block(0x4000 | 10 << 5 | mjd >> 15, 0x198);
      b[2] = Block(mjd << 1 | hour >> 4, 0x168);
      b[3] = Block(hour << 12 | minute << 6 | 2, 0x1B4);
    } else if (g & 1) {
      const uint8_t s = g / 2 % 16;
      auto c = [&](int k) { return k < (int)sizeof(text) - 1 ? text[k] : '\r'; };
      b[1] = Block(0x2000 | 10 << 5 | s, 0x198);
      b[2] = Block(c(s * 4) << 8 | c(s * 4 + 1), 0x168);
      b[3] = Block(c(s * 4 + 2) << 8 | c(s * 4 + 3), 0x1B4);
    } else {
      const uint8_t s = g / 2 % 4;
      b[1] = Block(0x0408 | 10 << 5 | s, 0x198);
      b[2] = Block((205 + s) << 8 | (100 + s), 0x168);
      b[3] = Block(name[s * 2] << 8 | name[s * 2 + 1], 0x1B4);
    }
  }
  return b[i / 26] >> (25 - i % 26) & 1;
}

// ---------------------------------------------------------------- The bus
static void Command(const uint8_t *d, size_t n) {
  if (n < 3) return;
  if (d[0] == 0x14) state = 1;
  if (d[0] == 0x40 && d[1] == 5) state = 2;
  if ((d[0] == 0x20 || d[0] == 0x21) && d[1] == 1 && n >= 7) {
    tuned = d[5] << 8 | d[6];
    tunes++;
    rdsStart = esp_timer_get_time();
    rdsRead = 0;
  }
  if (d[0] == 0xFA && d[1] == 2 && n >= 9) memory[d[5] << 8 | d[6]] = d[7] << 8 | d[8];
  if (d[1] >= 0x80) {
    memset(last, 0, sizeof(last));
    memcpy(last, d, min(n, sizeof(last)));
  }
}

#ifdef ATTAKY                                                        // Its keys (AW9523), touch panel (FT6636, never touched) and fuel gauge (INA219, 4 V) on the other bus
static void ScreenShow();
static uint32_t heldUntil[208];
static uint8_t mainRegister = 0;
static bool MainBus(uint16_t to) { return to == ATTAKY_AW9523_ADDR || to == ATTAKY_FT6636_ADDR || to == ATTAKY_INA219_ADDR; }
#else
static uint32_t heldUntil[40];
#endif

extern "C" esp_err_t EmuWrite(uint8_t bus, uint16_t to, const uint8_t *d, size_t n, uint32_t ms) {
#ifdef ATTAKY
  if (bus == 1 && MainBus(to)) {
    if (n) mainRegister = d[0];
    return ESP_OK;
  }
#endif
  if (to != 0x64) return ESP_FAIL;
  writes++;
  if (n) {
    const uint32_t key = d[0] == 0x1B ? 0x1B00 : (uint32_t)d[0] << 8 | (n > 1 ? d[1] : 0);
    counts[key].n++;
    counts[key].bytes += n + 1;
  }
  delayMicroseconds((n + 1) * 45 / 2);                               // 9 bits at 400 kHz
  if (n == 3 && d[0] == 0x1C) patchMode = d[2] != 0;
  if (n && d[0] == 0x1B) {
    for (size_t i = 0; i < n; i++) {
      patchCrc ^= d[i];
      for (uint8_t k = 0; k < 8; k++) patchCrc = patchCrc >> 1 ^ (patchCrc & 1 ? 0xEDB88320 : 0);
    }
    patchBytes += n;
  } else if (n >= 3 && d[0] == 0x1E) {
    state = 0;
    patchCrc = patchBytes = 0;
  } else {
    Command(d, n);
  }
  return ESP_OK;
}

// A word of the memory of the tuner, the same for the command that reads one and the one that reads four
static uint16_t Cell(uint16_t address, uint8_t noise) {
  if (address == 0x1EC9 || address == 0x1ECA) return address & 1 ? 9700 : -9700;      // The deviation: highest and lowest, 50 kHz
  if (address == 0x0BF8) return 0x4B00;
  auto it = memory.find(address);
  if (it != memory.end()) return it->second;
  if (address >= 0x1ECD && address < 0x1F40) return (uint8_t)(int8_t)(60 * sinf(address * 0.7f)) * 0x0101;   // The samples of the MPX view
  return 0x0100 + noise * 256;
}

extern "C" esp_err_t EmuRead(uint8_t bus, uint16_t to, uint8_t *a, size_t n, uint32_t ms, size_t *got) {
  *got = 0;
#ifdef ATTAKY
  if (bus == 1 && MainBus(to)) {
    memset(a, 0, n);
    if (to == ATTAKY_AW9523_ADDR && mainRegister == 0) {
      ScreenShow();
      a[0] = 0xFF;
      for (uint8_t i = 0; i < 8; i++) if ((int32_t)(heldUntil[ATTAKY_BUTTON + i] - millis()) > 0) a[0] &= ~(1 << i);
    }
    if (to == ATTAKY_INA219_ADDR && n == 2) a[0] = 1000 >> 5, a[1] = (uint8_t)(1000 << 3);
    *got = n;
    return ESP_OK;
  }
#endif
  if (to != 0x64) return ESP_FAIL;
  reads++;
  delayMicroseconds((n + 1) * 45 / 2);
  uint16_t w[8] = {0};
  const uint64_t now = esp_timer_get_time();
#ifdef EMU_SCREEN                                                    // For screens that can be compared
  const uint8_t noise = 0;
#else
  const uint8_t noise = now >> 14 & 7;
#endif
  switch (last[0] << 8 | last[1]) {
    case 0x4080: w[0] = state; break;
    case 0x4082: w[0] = 0x0903; w[1] = 0x0100; w[2] = 0x0200; break;
    case 0x2080: case 0x2081: case 0x2180: case 0x2181:
      w[0] = 0x8000 | (now / 1000 % 1000);
      w[1] = (Station() ? 520 : 60) + noise;
      w[2] = Station() ? 15 + noise : 700;
      w[3] = Station() ? 12 : 400;
      w[4] = Station() ? 3 : 200;
      w[5] = 2360;
      w[6] = 600 + noise * 40;
      break;
    case 0x2085: w[0] = Station() ? 0x8000 : 0; break;
    case 0x2082: case 0x2083: {
      uint64_t have = (now - rdsStart) * 19 / 16000;                 // 1187.5 a second
      if (have > rdsRead + 1200) rdsRead = have - 1200;
      if (have >= rdsRead + 32) {
        uint32_t bits = 0;
        for (uint8_t i = 0; i < 32; i++) bits = bits << 1 | (Station() ? Bit(rdsRead + i) : (esp_random() & 1));
        rdsRead += 32;
        w[0] = 0x8000;
        w[1] = bits >> 16;
        w[2] = bits;
      }
    } break;
    case 0xFA82: w[0] = Cell(last[5] << 8 | last[6], noise); break;
    case 0xFA81: for (uint8_t i = 0; i < 4; i++) w[i] = Cell((last[5] << 8 | last[6]) + i, noise); break;
  }
  for (size_t i = 0; i < n && i < 16; i++) a[i] = i & 1 ? w[i / 2] : w[i / 2] >> 8;
  *got = n;
  return ESP_OK;
}

extern "C" esp_err_t EmuWriteRead(uint8_t bus, uint16_t to, const uint8_t *out, size_t n, uint8_t *in, size_t m, uint32_t ms, size_t *got) {
  const esp_err_t r = EmuWrite(bus, to, out, n, ms);
  return r == ESP_OK ? EmuRead(bus, to, in, m, ms, got) : r;
}

// ---------------------------------------------------------------- The display: in a build with EMU_FLAGS=-DEMU_SCREEN what the library sends goes to the file "screen"
#include <soc/spi_reg.h>
#ifdef ATTAKY
#define SPI_MOSI_DLEN_REG SPI_MS_DLEN_REG
uint32_t EmuRegs[64];                                                // See screen.py
#undef REG_SPI_BASE
#define REG_SPI_BASE(i) ((uint32_t)EmuRegs)
#define EMU_KEYS 47                                                  // Pins that nothing uses
#else
#define EMU_KEYS 9
#endif
int EmuCommand = 0;                                                  // The D/C line, set by the library (screen.py)
static uint32_t screenBytes = 0;

static int Host(int call, int a, const void *b, int c) {             // A file of the computer, through the emulator (semihosting)
  register int a2 asm("a2") = call, a3 asm("a3") = a, a4 asm("a4") = (int)b, a5 asm("a5") = c;
  asm volatile("simcall" : "+a"(a2), "+a"(a3) : "a"(a4), "a"(a5) : "memory");
  return a2;
}

static uint8_t out[4096];
static uint32_t outUsed = 0;
static void ScreenFlush() {
#ifdef EMU_SCREEN
  static int file = -1;
  if (file < 0) file = Host(5, (int)"screen", (void *)0x8001, 0);                // To write, binary on Windows. run.py has made it
  if (outUsed) Host(4, file, out, outUsed);
#endif
  outUsed = 0;
}

static void ScreenShow() {                                          // Whoever waits for a button does not come back to loop(): the last characters stayed here
  static uint32_t at = 0;
  if (outUsed && millis() - at > 20) {
    at = millis();
    ScreenFlush();
  }
}

extern "C" void EmuSpi() {
  const uint32_t n = ((READ_PERI_REG(SPI_MOSI_DLEN_REG(3)) & 0xFFFFFF) + 1) / 8;
  screenBytes += n;
#ifdef EMU_SCREEN
  if (outUsed + 80 > sizeof(out)) ScreenFlush();
  out[outUsed++] = n | EmuCommand << 7;
  for (uint32_t i = 0; i < n; i += 4) {
    const uint32_t w = READ_PERI_REG(SPI_W0_REG(3) + i);
    memcpy(out + outUsed + i, &w, 4);
  }
  outUsed += n;
#endif
}

// ---------------------------------------------------------------- Buttons and battery. The second serial port takes "<pin> <ms>": hold that button; "r <clicks>": the knob
extern "C" int __wrap_digitalRead(uint8_t pin) {
  ScreenShow();
  return pin < sizeof(heldUntil) / 4 && (int32_t)(heldUntil[pin] - millis()) > 0 ? LOW : HIGH;
}
extern "C" uint16_t __wrap_analogRead(uint8_t pin) { return 2200; }
extern "C" uint32_t __wrap_analogReadMilliVolts(uint8_t pin) { return 1900; }
extern const char *textUI(uint16_t number);
extern volatile int rotary;
extern int rotaryclicks;

static void Keys() {
  static char line[24];
  static uint8_t n = 0;
  static bool open = false;
  if (!open) {
    open = true;
    Serial1.begin(115200, SERIAL_8N1, EMU_KEYS, EMU_KEYS + 1);
  }
  while (Serial1.available()) {
    const char c = Serial1.read();
    if (c != '\n' && n < sizeof(line) - 1) { line[n++] = c; continue; }
    line[n] = 0;
    n = 0;
    int a = 0, b = 0;
    if (line[0] == 't') {                                        // Every station of the list, see check_stations.py
      uint32_t crc = 0, found = 0, since = micros();
      char call[7], where[3];
      for (uint32_t f = 8790; f < 10800; f++) if (f % 10 < 2) for (uint32_t pi = f % 7; pi < 65536; pi += 7) if (findUSAStation(f, pi, call, where)) {
        crc = esp_rom_crc32_le(crc, (uint8_t *)call, strlen(call));
        crc = esp_rom_crc32_le(crc, (uint8_t *)where, strlen(where));
        found++;
      }
      extern byte language;
      const byte own = language;
      uint32_t texts = 0, length = 0;
      for (language = 0; language < 23; language++) for (uint16_t i = 0; i < 387; i++) {
        const char *text = textUI(i);
        texts = esp_rom_crc32_le(texts, (uint8_t *)text, strlen(text) + 1);
        length += strlen(text) + 1;
      }
      language = own;
      Serial.printf("#texts %lu %08lX\n", length, texts);
      Serial.printf("#stations %lu %08lX %lu us\n", found, crc, micros() - since);
    } else if (line[0] == 'r') {
      rotaryclicks = atoi(line + 1);
      rotary = rotaryclicks > 0 ? 1 : -1;
    } else if (sscanf(line, "%d %d", &a, &b) == 2 && a >= 0 && a < (int)(sizeof(heldUntil) / 4)) heldUntil[a] = millis() + b;
  }
}

// ---------------------------------------------------------------- What the radio does with its time
extern "C" void __real__Z4loopv();
extern "C" void *volatile pxCurrentTCBs[2];
static uint32_t *samples = nullptr;
static volatile uint32_t taken = 0;
static const uint32_t SAMPLES = 3000;

static bool IRAM_ATTR Sample(gptimer_handle_t, const gptimer_alarm_event_data_t *, void *) {
  if (taken < SAMPLES) {
    const uint32_t *frame = *(uint32_t *const *)pxCurrentTCBs[1];    // What the interrupt put aside: exit, pc, ps, a0
    samples[taken] = frame[1];
    taken = taken + 1;
  }
  return false;
}

static void Report() {
  static uint32_t at = 0;
  const uint32_t now = millis();
  if (now - at < 5000) return;
  const float s = (now - at) / 1000.0f;
  if (at) {
    Serial.printf("#emu loops %.0f/s longest %lu us writes %.0f/s reads %.0f/s tuned %lu tunes %lu patch %08lX %lu heap %u min %u largest %u\n", loops / s, loopLongest, writes / s, reads / s, tuned, tunes, patchCrc, patchBytes,
                  heap_caps_get_free_size(MALLOC_CAP_8BIT), heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    Serial.printf("#screen %.0f bytes/s\n", screenBytes / s);
    for (auto &c : counts) if (c.second.n / s >= 1) Serial.printf("#bus %04lX %.0f/s %.0f bytes/s\n", c.first, c.second.n / s, c.second.bytes / s);
    Serial.printf("#rds pi %04X ps '%s' rt '%s' level %d\n", radio.rds.correctPI, radio.rds.stationName.c_str(), radio.rds.stationText.c_str(), SStatus);
  }
  counts.clear();
  loops = loopLongest = writes = reads = screenBytes = 0;
  at = millis();
}

extern "C" void __wrap__Z4loopv() {
  static bool first = true;
  if (first) {
    first = false;
    Serial.printf("#emu ready at %lu ms heap %u min %u\n", millis(), heap_caps_get_free_size(MALLOC_CAP_8BIT), heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
  }
#ifdef EMU_PROFILE
  static gptimer_handle_t t;
  if (!samples && millis() > 25000) {
    samples = (uint32_t *)malloc(SAMPLES * 4);
    gptimer_config_t c = {};
    c.clk_src = GPTIMER_CLK_SRC_DEFAULT;
    c.direction = GPTIMER_COUNT_UP;
    c.resolution_hz = 1000000;
    gptimer_new_timer(&c, &t);
    gptimer_event_callbacks_t e = {};
    e.on_alarm = Sample;
    gptimer_register_event_callbacks(t, &e, nullptr);
    gptimer_alarm_config_t a = {};
    a.alarm_count = 997;
    a.flags.auto_reload_on_alarm = true;
    gptimer_set_alarm_action(t, &a);
    gptimer_enable(t);
    gptimer_start(t);
  }
  if (taken == SAMPLES) {
    gptimer_stop(t);
    for (uint32_t i = 0; i < SAMPLES; i += 12) {
      Serial.print("#pc");
      for (uint32_t k = i; k < i + 12; k++) Serial.printf(" %08lX", samples[k]);
      Serial.println();
    }
    taken = SAMPLES + 1;
  }
#endif
  Keys();
  ScreenFlush();
  const uint32_t since = micros();
  __real__Z4loopv();
  loops++;
  loopLongest = max<uint32_t>(loopLongest, micros() - since);
  Report();
}

// Who asked for a restart
#include <esp_debug_helpers.h>
extern "C" void __real_esp_restart();
extern "C" void __wrap_esp_restart() {
  Serial.printf("#restart TEF %u eeprom %u\n", TEF, EEPROM.readByte(EE_BYTE_TEF));
  esp_backtrace_print(8);
  Serial.flush();
  __real_esp_restart();
}
