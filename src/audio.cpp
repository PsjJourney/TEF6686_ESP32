#include "audio.h"
#include <Wire.h>
#include <nvs.h>
#include <WiFi.h>
#include <lwip/sockets.h>
#include "TEF668X.h"
#include "Tuner_Interface.h"
#include "constants.h"
#include "audio_table.h"
#include "update.h"
#include "room.h"
#include "bt.h"
#include <esp_timer.h>
#include <esp_private/cache_utils.h>
#include <esp_debug_helpers.h>
#include <esp_cpu_utils.h>
#include <esp_rom_sys.h>
#include <freertos/task_snapshot.h>
#include <freertos/xtensa_context.h>
#include <esp_heap_caps.h>
#include <esp_intr_alloc.h>
#include <esp_private/periph_ctrl.h>
#include <esp_rom_gpio.h>
#include <hal/i2c_ll.h>
#include <hal/gpio_ll.h>
#include <soc/gpio_sig_map.h>

extern uint8_t tefAddress;

AudioTiming audioTiming = {31, 14, 0, 10, 13, 162, 5};               // Measured on a DP-666 with the clock line pushed. Below 30 the tuner refuses, and a sample earlier than 11 gets wrong bits
volatile AudioStats audioStats;
// Blocks behind before a command waits, us before a read is cut off, us from a read to a command, us from a command to a read, bytes that
// stay free, ms between two parts of the C/N, ms between two deviations, way to restart (0: on the pins, 1: off the pins with a stop),
// commands by the controller of the sound (1) or by Wire (0), clock line pushed, blocks behind from which the 9th bits stay in the tuner.
// "~=<place>,<value>" on the USB port changes them until the next start
volatile uint16_t audioTune[11] = {4, 300, 250, 200, 14000, 50, 50, 1, 1, 1, 10};
static volatile uint32_t stuckLines = 0, stuckState = 0;

static hw_timer_t *volatile timer = nullptr;
static intr_handle_t interrupt = nullptr;
// Block n is at n % ringSize. With Wi-Fi on there is little room for it in the normal memory, but part of the memory for code
// is free. That one only takes whole words, hence volatile: no memcpy()
static const uint8_t WORDS = (AUDIO_BYTES + 3) / 4;
static volatile uint32_t *ring = nullptr;
static uint16_t ringSize = 0;
static volatile uint32_t written = 0;
static volatile bool paused = true, inFlight = false;
static portMUX_TYPE busLock = portMUX_INITIALIZER_UNLOCKED;
static bool rawMode = false;
static uint32_t want, asked;                                        // Block n is in place n % AUDIO_PLACES of the tuner, its number is n + offset
static uint8_t offset, turn, wait_, skip;
static bool synced, settled;                                        // Settled: it has been up to the newest block once
static volatile uint32_t refTime, refWant;                          // At this time the tuner had written the blocks before this one
static volatile uint32_t startedAt = 0;

// What went on when sound got lost: "~!" shows it. A stall is a time without interrupts, with the place that kept them off
struct Hole {
  uint32_t at, behind, sinceTake, pause, sinceResume, pauses, stall, sinceStall, pc, from, jump;
};
static Hole holes[8];
static volatile uint32_t holeCount = 0, tookAt = 0, resumedAt = 0, lastPause = 0, burst = 0, tickAt = 0, stall = 0, stallAt = 0, stallPc = 0, stallFrom = 0;

static bool nine = false;                                            // The patch with 9 bits. It takes the register where we read from as the request

#if CONFIG_IDF_TARGET_ESP32                                          // Another chip has another I2C controller: no sound there, see the #else
static const uint32_t FINISHED = I2C_TRANS_COMPLETE_INT_RAW_M | I2C_ACK_ERR_INT_RAW_M | I2C_TIME_OUT_INT_RAW_M | I2C_ARBITRATION_LOST_INT_RAW_M;
#endif

// The reading goes on while the radio writes to its flash (36 ms, a while after a change of station). Nothing in the flash can be used then,
// so what the interrupt needs is in the memory: no micros(), no tables, and Restart() waits for Tick(), which has to wait too
static inline __attribute__((always_inline)) uint32_t Now() {
  return (uint32_t)esp_timer_get_time();
}

static uint8_t bytes = AUDIO_BYTES;                                 // Of the read that is on its way
static volatile uint32_t blockTime = 3034;                          // One block, in us / 16

// Blocks that the tuner has and we do not
static inline __attribute__((always_inline)) int32_t Behind() {
  return (int32_t)((Now() - refTime) * 16 / blockTime) - (int32_t)(want - refWant);
}

#if CONFIG_IDF_TARGET_ESP32
static void IRAM_ATTR Launch() {
  // The number of the block for the next time, then the block that was asked for the last time
  uint8_t tx[5] = {(uint8_t)(tefAddress << 1)}, n = 1;
  bytes = AUDIO_BYTES;
  if (nine) {                                                       // Two bytes less. The tuner reads the same from all registers from 20 on. Not E0 and up: commands
    turn = turn == 0xC0 ? 0x80 : turn == 0x80 ? 0xA0 : 0xC0;
    tx[n++] = turn | asked % AUDIO_PLACES;
    if (synced && !rawMode && Behind() > (int32_t)audioTune[10]) bytes = AUDIO_BYTES - 2;
  } else {
    tx[n++] = 0x07;
    tx[n++] = ++turn;
    tx[n++] = asked % AUDIO_PLACES * 9;
  }
  tx[n++] = tefAddress << 1 | 1;
  i2c_dev_t *hw = &I2C1;
  i2c_ll_txfifo_rst(hw);
  i2c_ll_rxfifo_rst(hw);
  i2c_ll_clear_intr_mask(hw, I2C_LL_INTR_MASK);
  i2c_ll_write_txfifo(hw, tx, n);
  static const DRAM_ATTR uint32_t cmds[] = {
    (0 << 11),                                                      // Start
    (1 << 11) | (1 << 8) | 4,                                       // Write 4 with a check of the acknowledge
    (0 << 11),
    (1 << 11) | (1 << 8) | 1,
    (2 << 11) | (AUDIO_BYTES - 1),                                  // Read, acknowledge
    (2 << 11) | (1 << 10) | 1,                                      // The last without
    (3 << 11)                                                       // Stop
  };
  for (uint8_t i = 0; i < 7; i++) hw->command[i].val = cmds[i];
  if (nine) hw->command[1].val = (1 << 11) | (1 << 8) | 2;
  hw->command[4].val = (2 << 11) | (bytes - 1);
  i2c_ll_enable_intr_mask(hw, FINISHED);
  startedAt = Now();
  inFlight = true;
  i2c_ll_start_trans(hw);
}


// The clock line goes up by itself through a resistor, which takes longer than the rest of a bit. We are the only one that drives it, and the
// tuner refuses when it is busy but never holds it down: so push it, as weakly as the pin can (5 mA)
static inline __attribute__((always_inline)) void Clock(bool push) {
  gpio_ll_set_drive_capability(&GPIO, (gpio_num_t)SCL, push ? GPIO_DRIVE_CAP_0 : GPIO_DRIVE_CAP_DEFAULT);
  if (push) gpio_ll_od_disable(&GPIO, (gpio_num_t)SCL); else gpio_ll_od_enable(&GPIO, (gpio_num_t)SCL);
}

// The other patches hand over a block at once, and with the faster clock that comes too late now and then
static inline __attribute__((always_inline)) void Speed() {
  const bool push = nine && audioTune[9];
  i2c_ll_set_scl_timing(&I2C1, push ? audioTiming.high : 18, push ? audioTiming.low : 20);
  i2c_ll_set_sda_timing(&I2C1, push ? audioTiming.sample : 16, audioTiming.hold);
}

static void Setup() {
  i2c_dev_t *hw = &I2C1;
  periph_module_enable(PERIPH_I2C1_MODULE);
  periph_module_reset(PERIPH_I2C1_MODULE);
  hw->ctr.val = 0;
  hw->ctr.ms_mode = 1;
  hw->ctr.sda_force_out = 1;                                        // Open drain by the pins
  hw->ctr.scl_force_out = 1;
  i2c_ll_disable_intr_mask(hw, I2C_LL_INTR_MASK);
  i2c_ll_set_data_mode(hw, I2C_DATA_MODE_MSB_FIRST, I2C_DATA_MODE_MSB_FIRST);
  i2c_ll_enable_fifo_mode(hw, true);
  Speed();
  i2c_ll_master_set_start_timing(hw, 40, 40);
  i2c_ll_master_set_stop_timing(hw, 40, 40);
  i2c_ll_set_tout(hw, 80 * 60);
  i2c_ll_master_set_filter(hw, audioTiming.filter);
  Clock(nine && audioTune[9]);
}

// Only one controller is on the pins. The other must not even hear it: the driver of Wire would take the sound for an
// answer and write it to nowhere, which stopped the radio
static void Route(bool audio) {
  const uint32_t idle = GPIO_MATRIX_CONST_ONE_INPUT, since = micros();
  // A controller that gets a line that is low takes it for the start of a transfer by another one, and waits
  while (!(gpio_ll_get_level(&GPIO, (gpio_num_t)SDA) && gpio_ll_get_level(&GPIO, (gpio_num_t)SCL)) && micros() - since < 100) {}
  if (audio) {
    esp_rom_gpio_connect_in_signal(idle, I2CEXT0_SCL_IN_IDX, false);
    esp_rom_gpio_connect_in_signal(idle, I2CEXT0_SDA_IN_IDX, false);
  } else {
    esp_rom_gpio_connect_in_signal(idle, I2CEXT1_SCL_IN_IDX, false);
    esp_rom_gpio_connect_in_signal(idle, I2CEXT1_SDA_IN_IDX, false);
  }
  esp_rom_gpio_connect_out_signal(SDA, audio ? I2CEXT1_SDA_OUT_IDX : I2CEXT0_SDA_OUT_IDX, false, false);
  esp_rom_gpio_connect_out_signal(SCL, audio ? I2CEXT1_SCL_OUT_IDX : I2CEXT0_SCL_OUT_IDX, false, false);
  esp_rom_gpio_connect_in_signal(SDA, audio ? I2CEXT1_SDA_IN_IDX : I2CEXT0_SDA_IN_IDX, false);
  esp_rom_gpio_connect_in_signal(SCL, audio ? I2CEXT1_SCL_IN_IDX : I2CEXT0_SCL_IN_IDX, false);
}

// After a refused read or one that does not end the controller keeps the bus for busy, and the next start never comes. A reset clears that,
// but its own pulses on the lines make it busy again: so off the pins first. They stay high meanwhile
static void IRAM_ATTR Restart() {
  if (!audioTune[7]) {
    Setup();
    return;
  }
  const uint32_t idle = GPIO_MATRIX_CONST_ONE_INPUT;
  esp_rom_gpio_connect_in_signal(idle, I2CEXT1_SCL_IN_IDX, false);
  esp_rom_gpio_connect_in_signal(idle, I2CEXT1_SDA_IN_IDX, false);
  gpio_ll_set_level(&GPIO, (gpio_num_t)SDA, 1);
  gpio_ll_set_level(&GPIO, (gpio_num_t)SCL, 1);
  esp_rom_gpio_connect_out_signal(SDA, SIG_GPIO_OUT_IDX, false, false);
  esp_rom_gpio_connect_out_signal(SCL, SIG_GPIO_OUT_IDX, false, false);
  Setup();
  // Like the driver of Wire does it. A tuner that was cut off in a read waits for the clock with the data line low, and without a stop it
  // waits for more
  esp_rom_delay_us(1);
  if (!gpio_ll_get_level(&GPIO, (gpio_num_t)SDA)) audioStats.stuck++;
  gpio_ll_set_level(&GPIO, (gpio_num_t)SCL, 0);
  esp_rom_delay_us(1);
  for (uint8_t i = 0; i < 9 && !gpio_ll_get_level(&GPIO, (gpio_num_t)SDA); i++) {
    gpio_ll_set_level(&GPIO, (gpio_num_t)SCL, 1);
    esp_rom_delay_us(1);
    gpio_ll_set_level(&GPIO, (gpio_num_t)SCL, 0);
    esp_rom_delay_us(1);
  }
  gpio_ll_set_level(&GPIO, (gpio_num_t)SDA, 0);
  esp_rom_delay_us(1);
  gpio_ll_set_level(&GPIO, (gpio_num_t)SCL, 1);
  esp_rom_delay_us(1);
  gpio_ll_set_level(&GPIO, (gpio_num_t)SDA, 1);
  esp_rom_delay_us(1);
  esp_rom_gpio_connect_out_signal(SDA, I2CEXT1_SDA_OUT_IDX, false, false);
  esp_rom_gpio_connect_out_signal(SCL, I2CEXT1_SCL_OUT_IDX, false, false);
  esp_rom_gpio_connect_in_signal(SDA, I2CEXT1_SDA_IN_IDX, false);
  esp_rom_gpio_connect_in_signal(SCL, I2CEXT1_SCL_IN_IDX, false);
}

static void IRAM_ATTR Take() {
  i2c_dev_t *hw = &I2C1;
  uint32_t words[WORDS];
  uint8_t *in = (uint8_t *)words;
  const uint32_t state = hw->int_raw.val;
  uint32_t n;
  i2c_ll_get_rxfifo_cnt(hw, &n);
  if ((state & (I2C_ACK_ERR_INT_RAW_M | I2C_TIME_OUT_INT_RAW_M | I2C_ARBITRATION_LOST_INT_RAW_M)) || n != bytes) {
    audioStats.errors++;                                            // Mostly right after a command: the tuner is busy
    Restart();
    asked = want;
    skip = 1;
    wait_ = 1;
    return;
  }
  i2c_ll_read_rxfifo(hw, in, bytes);
  words[WORDS - 1] = nine ? words[WORDS - 1] & 0xFFFF | 0x10000 : words[WORDS - 1] & 0xFFFF;
  if (bytes != AUDIO_BYTES) {
    in[1] |= AUDIO_SHORT;
    in[16] = in[17] = 0;
    audioStats.shorts++;
  }
  const uint32_t now = Now(), quiet = now - tookAt;
  tookAt = now;
  if (!rawMode) {
    if (skip) {                                                     // This one was asked before the pause or the miss
      skip--;
      asked = want + 1;
      return;
    }
    const uint8_t number = in[0];
    if (!synced) {
      offset = number - want;
      refTime = Now();
      refWant = want;
      synced = true;
    }
    const uint8_t ahead = number - want - offset;                   // A place gets every 28th block, so 28 * rounds, of which 8 bits are left
    if (ahead) {
      const uint8_t rounds = (ahead >> 2) * 55 & 63;                // 7 * 55 = 1 modulo 64
      const uint32_t jump = AUDIO_PLACES * rounds - (AUDIO_PLACES - 8);
      static uint8_t bad = 0;
      asked = want;
      skip = 1;
      if (ahead & 3 || (rounds != 63 && (int32_t)jump > Behind() + 2 * AUDIO_PLACES)) {
        // Not a number that can be: the tuner stands still for a millisecond after some tunes, and what is read is something old. To believe it
        // made holes of a whole second. Only when it stays like that the count starts anew
        if (++bad > 40) {
          bad = 0;
          synced = false;
        }
        return;
      }
      bad = 0;
      if (rounds == 63) {                                    // Still the one of the round before: let the tuner get ahead
        audioStats.early++;
        settled = true;
        refTime = Now();
        refWant = want;
        // Ask again at once: in a pause nothing would go on while the radio writes to its flash, and that takes longer than the tuner keeps the sound
      } else {                                                      // Too late, this place has a newer block. The oldest that are left come next
        if (settled) audioStats.lost += jump;
        if (settled) holes[holeCount % 8] = {Now() / 1000U, (uint32_t)Behind(), quiet, lastPause, now - resumedAt, burst, stall, now - stallAt, stallPc, stallFrom, jump};
        if (settled) holeCount = holeCount + 1;
        asked = want += jump;
        refTime = Now();
        refWant = want + AUDIO_PLACES - 8;
      }
      return;
    }
    want++;
    asked = want + 1;
  }
  if (!rawMode && !settled) return;                                 // What the tuner had from before the start
  volatile uint32_t *to = ring + written % ringSize * WORDS;
  for (uint8_t i = 0; i < WORDS; i++) to[i] = words[i];
  written = written + 1;
  audioStats.blocks++;
}

// The end of a read: the next one follows at once
static void IRAM_ATTR Finished(void *) {
  portENTER_CRITICAL_ISR(&busLock);
  const bool flash = spi_flash_cache_enabled();
  const uint32_t state = I2C1.int_raw.val;
  uint32_t n;
  i2c_ll_get_rxfifo_cnt(&I2C1, &n);
  const bool good = (state & FINISHED) == I2C_TRANS_COMPLETE_INT_RAW_M && n == bytes;
  if (inFlight && (state & FINISHED) && (flash || good)) {
    Take();
    inFlight = false;
    if (!flash) wait_ = 0;                                          // Tick() does not come: ask again at once
    if (!paused && !wait_) Launch();
  }
  if (!inFlight || (!flash && !good)) i2c_ll_disable_intr_mask(&I2C1, I2C_LL_INTR_MASK);
  portEXIT_CRITICAL_ISR(&busLock);
}

// Starts again after a wait, and when a read does not end
static void IRAM_ATTR Tick() {
  portENTER_CRITICAL_ISR(&busLock);
  audioStats.ticks++;
  const uint32_t now = micros();
  if (now - tickAt > 500 && now - tickAt < 1000000) {
    const XtExcFrame *e = *(const XtExcFrame **)xTaskGetCurrentTaskHandle();
    stall = now - tickAt;
    stallAt = now;
    stallPc = e->pc;
    stallFrom = e->a0;
  }
  tickAt = now;
  if (inFlight) {
    if (micros() - startedAt > audioTune[1] && !paused) {
      if (I2C1.int_raw.val & FINISHED) {                            // Done, only its interrupt did not come
        audioStats.missed++;
        Take();
      } else {
        audioStats.late++;
        stuckState = I2C1.status_reg.val;
        stuckLines = gpio_ll_get_level(&GPIO, (gpio_num_t)SDA) << 1 | gpio_ll_get_level(&GPIO, (gpio_num_t)SCL);
        asked = want;
        skip = 1;
        wait_ = 0;
        Restart();
      }
      inFlight = false;
      if (!wait_) Launch();
    }
  } else if (!paused) {
    if (wait_) wait_--;
    else Launch();
  }
  portEXIT_CRITICAL_ISR(&busLock);
}

// With the tuner locked: the reading starts when the lock is given back
bool AudioBusStart(bool raw) {
  AudioBusStop();
  // As much as there is, at least 0.1 s
  if (!ring) {
    ringSize = heap_caps_get_free_size(MALLOC_CAP_8BIT) > 40000 ? 768 : 512;   // 0.15 or 0.1 s. Most of this comes out of the normal memory
    while (!(ring = (uint32_t *)heap_caps_malloc(ringSize * WORDS * 4, MALLOC_CAP_EXEC | MALLOC_CAP_32BIT)) && ringSize > 256) ringSize -= 128;
  }
  if (!ring) {
    ring = (uint32_t *)heap_caps_malloc(ringSize * WORDS * 4, MALLOC_CAP_32BIT);
  }
  if (!ring) return false;
  rawMode = raw;
  want = asked = 0;
  wait_ = 0;
  skip = 1;
  synced = settled = false;
  memset((void *)&audioStats, 0, sizeof(audioStats));
  Setup();
  paused = true;
  if (!interrupt && esp_intr_alloc(ETS_I2C_EXT1_INTR_SOURCE, ESP_INTR_FLAG_LOWMED | ESP_INTR_FLAG_IRAM, Finished, nullptr, &interrupt) != ESP_OK) return false;
  timer = timerBegin(1000000);
  if (!timer) return false;
  timerAttachInterrupt(timer, Tick);
  timerAlarm(timer, audioTiming.period, true, 0);
  return true;
}

void AudioBusStop() {
  if (!timer) return;
  AudioBusPause();
  hw_timer_t *const old = timer;
  timer = nullptr;
  timerEnd(old);
  Clock(false);
  // The ring stays: a listener may be reading it
  periph_module_disable(PERIPH_I2C1_MODULE);
}

#else
bool AudioBusStart(bool) { return false; }
void AudioBusStop() {}
#endif

static uint32_t pausedAt = 0, pauses = 0, pausedTime = 0, longest = 0;   // What the other commands take, us

// Before a command: the tuner keeps 28 blocks (5.3 ms), and the longest group of commands takes 4 ms. So first read what is there, or
// commands one after the other make holes in the sound
void AudioBusCatchUp() {
  if (!timer || paused) return;
  const uint32_t since = millis();
  while (synced && Behind() > (int32_t)audioTune[0] && millis() - since < 40) vTaskDelay(1);
}

// The tuner handles a command some time after it came in
static uint32_t wroteAt = 0;
static bool wrote = false;

void AudioBusWrote(bool write) {
  wrote = write;
  wroteAt = micros();
}

uint32_t AudioBusSince() {
  return micros() - startedAt;
}

#if CONFIG_IDF_TARGET_ESP32
// The patch with 9 bits looks at the last register that was written, and the tuner loses a command when that happens at the wrong time
// (1 out of 5, so the level jumped). Register 07 says when it must not
static void Rest(bool on) {
  if (!nine) return;
  const uint8_t tx[] = {0x07, 0, on};
  for (uint8_t i = 0; i < 8 && !AudioBusTransfer(tx, sizeof(tx), nullptr, 0); i++) delayMicroseconds(20);
  if (on) delayMicroseconds(45);                                    // Two frames, until it has seen it
}

void AudioBusPause() {
  if (!timer || paused) return;
  pausedAt = micros();
  portENTER_CRITICAL(&busLock);
  paused = true;
  portEXIT_CRITICAL(&busLock);
  const uint32_t since = micros();
  while (inFlight && micros() - since < 400) {}
  if (inFlight) {                                                   // Stuck: the controller starts again
    inFlight = false;
    audioStats.late++;
    Restart();
  }
  while (micros() - startedAt < audioTune[2]) {}                             // The patch still writes the block that was asked, where the answers to commands come too
  Route(false);
  Rest(true);
}

// Wire takes 0.4 ms to read a word and stops the radio after some refusals, this does it in 0.15 ms
bool AudioBusTransfer(const uint8_t *out, uint8_t n, uint8_t *in, uint8_t m, uint8_t to) {
  i2c_dev_t *hw = &I2C1;
  while (wrote && micros() - wroteAt < 60) {}                       // An answer that is read too soon is the one before
  Route(true);
  i2c_ll_disable_intr_mask(hw, I2C_LL_INTR_MASK);
  i2c_ll_txfifo_rst(hw);
  i2c_ll_rxfifo_rst(hw);
  i2c_ll_clear_intr_mask(hw, I2C_LL_INTR_MASK);
  const uint8_t address = (to ? to : tefAddress) << 1 | (out ? 0 : 1);
  if (to && to != tefAddress) i2c_ll_set_scl_timing(hw, 100, 100);  // 400 kHz, the most for the clock and the keypad
  i2c_ll_write_txfifo(hw, &address, 1);
  uint8_t c = 0;
  hw->command[c++].val = 0 << 11;                                   // Start
  if (out) {
    i2c_ll_write_txfifo(hw, out, n);
    hw->command[c++].val = (1 << 11) | (1 << 8) | (n + 1);
  } else {
    hw->command[c++].val = (1 << 11) | (1 << 8) | 1;
    if (m > 1) hw->command[c++].val = (2 << 11) | (m - 1);
    hw->command[c++].val = (2 << 11) | (1 << 10) | 1;
  }
  hw->command[c].val = 3 << 11;                                     // Stop
  const uint32_t since = micros();
  i2c_ll_start_trans(hw);
  while (!(hw->int_raw.val & FINISHED) && micros() - since < 1000) {}
  uint32_t got = 0;
  i2c_ll_get_rxfifo_cnt(hw, &got);
  const bool ok = (hw->int_raw.val & FINISHED) == I2C_TRANS_COMPLETE_INT_RAW_M && got == (out ? 0 : m);
  if (ok && !out) i2c_ll_read_rxfifo(hw, in, m);
  if (!ok) Restart();                                               // Sets the speed too
  Speed();
  Route(false);
  return ok;
}

// All that uses Wire comes here: the clock, the keypad, the converter. With the sound on its driver must not run at all: after a refusal it
// writes to nowhere and the radio restarts. That happened when the clock was set from the internet
extern "C" {
esp_err_t __real_i2cWrite(uint8_t bus, uint16_t to, const uint8_t *data, size_t n, uint32_t ms);
esp_err_t __real_i2cRead(uint8_t bus, uint16_t to, uint8_t *data, size_t n, uint32_t ms, size_t *got);
esp_err_t __real_i2cWriteReadNonStop(uint8_t bus, uint16_t to, const uint8_t *out, size_t n, uint8_t *in, size_t m, uint32_t ms, size_t *got);
esp_err_t __real_i2cSetClock(uint8_t bus, uint32_t hz);

static bool Ours(uint8_t bus, size_t n) {
  if (bus || !AudioBusActive()) return false;
  if (n <= 30) return true;
  AudioBusStop();                                                   // Too long for the controller. The loop starts the sound again
  return false;
}

esp_err_t __wrap_i2cWrite(uint8_t bus, uint16_t to, const uint8_t *data, size_t n, uint32_t ms) {
  static const uint8_t none = 0;
  Tuner_Lock();
  const esp_err_t r = Ours(bus, n) ? (AudioBusTransfer(data ? data : &none, n, nullptr, 0, to) ? ESP_OK : ESP_FAIL) : __real_i2cWrite(bus, to, data, n, ms);
  Tuner_Unlock();
  return r;
}

esp_err_t __wrap_i2cRead(uint8_t bus, uint16_t to, uint8_t *data, size_t n, uint32_t ms, size_t *got) {
  Tuner_Lock();
  esp_err_t r;
  if (n && Ours(bus, n)) {
    r = AudioBusTransfer(nullptr, 0, data, n, to) ? ESP_OK : ESP_FAIL;
    *got = r == ESP_OK ? n : 0;
  } else {
    r = __real_i2cRead(bus, to, data, n, ms, got);
  }
  Tuner_Unlock();
  return r;
}

esp_err_t __wrap_i2cWriteReadNonStop(uint8_t bus, uint16_t to, const uint8_t *out, size_t n, uint8_t *in, size_t m, uint32_t ms, size_t *got) {
  Tuner_Lock();
  esp_err_t r;
  if (Ours(bus, n > m ? n : m)) {
    r = __wrap_i2cWrite(bus, to, out, n, ms);
    if (r == ESP_OK) r = __wrap_i2cRead(bus, to, in, m, ms, got);
  } else {
    r = __real_i2cWriteReadNonStop(bus, to, out, n, in, m, ms, got);
  }
  Tuner_Unlock();
  return r;
}

esp_err_t __wrap_i2cSetClock(uint8_t bus, uint32_t hz) {
  return !bus && AudioBusActive() ? ESP_OK : __real_i2cSetClock(bus, hz);
}
}

void AudioBusResume() {
  if (!timer || !paused) return;
  while (wrote && micros() - wroteAt < audioTune[3]) {}
  wrote = false;
  Rest(false);
  Route(true);
  const uint32_t took = micros() - pausedAt;
  pauses++;
  pausedTime += took;
  if (took > longest) longest = took;
  burst = pausedAt - resumedAt < 3000 ? burst + 1 : 1;               // Pauses close together
  resumedAt = micros();
  lastPause = took;
  portENTER_CRITICAL(&busLock);
  asked = want;
  skip = 1;
  paused = false;
  if (!wait_) Launch();
  portEXIT_CRITICAL(&busLock);
}

#else
void AudioBusPause() {}
void AudioBusResume() {}
bool AudioBusTransfer(const uint8_t *, uint8_t, uint8_t *, uint8_t, uint8_t) { return false; }
#endif

// Only without listeners
void AudioBusFree() {
  AudioBusStop();
  heap_caps_free((void *)ring);
  ring = nullptr;
}

void AudioBusNine(bool on) {
  nine = on;
}

bool AudioBusActive() {
  return timer;
}

uint32_t AudioBusWritten() {
  return written;
}

// False when the block is not there yet. A reader that is too late goes on in the middle of the ring
bool AudioBusRead(uint32_t &position, uint8_t *block) {
  if (!ring) return false;
  const uint32_t ready = written - position;
  if (!ready || ready > 0x80000000UL) return false;
  if (ready > ringSize - 8) {
    audioStats.overflow++;
    position = written - (ringSize - 48);                           // Only what is gone: the rest goes out fast once the network is back
  }
  uint32_t words[WORDS];
  const volatile uint32_t *from = ring + position % ringSize * WORDS;
  for (uint8_t i = 0; i < WORDS; i++) words[i] = from[i];
  memcpy(block, words, AUDIO_BLOCK);
  position++;
  return true;
}

// ---------------------------------------------------------------- To the listeners

extern bool wifi, menu, menuopen, USBmode;
extern byte menupage, menuoption;
extern void ShowBtList();
extern void TestView(int what);
extern void StoreFrequency();
extern const char *textUI(uint16_t number);
extern uint32_t testMenu;
extern byte band, TEF;
extern TEF6686 radio;
extern unsigned int frequency, frequency_AM, frequency_AIR, frequency_OIRT;
extern uint16_t Tuner_Audio_Speed();
extern bool Tuner_Audio_Nine();

bool audioWifi = false, audioUsb = false, audioBt = false;
static bool savedWifi = false, savedUsb = false, savedBt = false;
volatile bool audioBtActive = false;
static TaskHandle_t task = nullptr;
static volatile uint16_t speed = 19200;                             // Of the tuner: frames per second * 64 / 1125 * 8
static volatile bool usbActive = false, serving = false;
static volatile uint8_t listeners = 0;
static volatile uint32_t usbBeat = 0;
static uint32_t usbPosition = 0;
static volatile int16_t usbAgain = -1;                              // Frame that did not reach the PC

// What stopped the radio the last time, in memory that a restart leaves alone
struct CrashNote {
  uint32_t magic, count, pc, length, trace[20], free, least, uptime;
  char reason[40];
};
static RTC_NOINIT_ATTR CrashNote crash;
static const uint32_t CRASH = 0x43525348;

static void IRAM_ATTR NoteCrash(arduino_panic_info_t *info, void *) {
  crash.count++;
  crash.pc = (uint32_t)info->pc;
  crash.length = info->backtrace_len < 20 ? info->backtrace_len : 20;
  for (uint8_t i = 0; i < crash.length; i++) crash.trace[i] = info->backtrace[i];
  uint8_t i = 0;
  for (; info->reason && info->reason[i] && i < sizeof(crash.reason) - 1; i++) crash.reason[i] = info->reason[i];
  crash.reason[i] = 0;
}

// A radio that hangs is of no use, and only the power switch helps. So when the main loop stands still for long, without waiting for a
// button either, it starts again and keeps where it was
volatile uint32_t loopBeat = 0;
uint8_t loopLimit = 90;                                             // Seconds. The tests take 12
extern TaskHandle_t loopTaskHandle;

static void Watch(void *) {
  if (serving) FreeGone();
  if (!loopBeat || (int32_t)(millis() - loopBeat) < loopLimit * 1000) return;
  crash.count++;
  strcpy(crash.reason, "main loop stands still");
  crash.length = 0;
  vTaskSuspend(loopTaskHandle);                                     // So that its place is on its stack
  delay(20);
  TaskSnapshot_t s;
  if (vTaskGetSnapshot(loopTaskHandle, &s) == pdTRUE) {
    const XtExcFrame *e = (const XtExcFrame *)s.pxTopOfStack;
    const XtSolFrame *o = (const XtSolFrame *)s.pxTopOfStack;
    esp_backtrace_frame_t f = {};
    if (e->exit) f = {(uint32_t)e->pc, (uint32_t)e->a1, (uint32_t)e->a0, e}; else f = {(uint32_t)o->pc, (uint32_t)o->a1, (uint32_t)o->a0, nullptr};
    crash.pc = esp_cpu_process_stack_pc(f.pc);
    while (crash.length < 20) {
      crash.trace[crash.length++] = esp_cpu_process_stack_pc(f.pc);
      if (!f.next_pc || !esp_backtrace_get_next_frame(&f)) break;
    }
  }
  esp_rom_software_reset_system();
}

static CrashNote last;                                              // As it was at the start

static void PrintCrash() {
  nvs_stats_t n;
  if (nvs_get_stats(nullptr, &n) == ESP_OK) Serial.printf("~settings used %u free %u of %u\n", (unsigned)n.used_entries, (unsigned)n.available_entries, (unsigned)n.total_entries);
  const CrashNote &crash = last;
  Serial.printf("~crash count %u reset %d free %u least %u uptime %u pc %08X %s :", (unsigned)crash.count, (int)esp_reset_reason(), (unsigned)crash.free, (unsigned)crash.least, (unsigned)crash.uptime, (unsigned)crash.pc, crash.reason);
  for (uint8_t i = 0; i < crash.length && i < 20; i++) Serial.printf(" %08X", (unsigned)crash.trace[i]);
  Serial.print("\n");
}

SoundStore soundStore = {};
static bool storeRead = false, storeOld = false;
static const char *const oldKeys[] = {"timing", "timing2", "wifi", "usb", "bt", "btvol", "btaddr", "btkey", "btname"};

void SoundStoreLoad() {
  if (storeRead) return;
  storeRead = true;
  SoundStore &s = soundStore;
  s.version = 1;
  s.level = 255;                                                    // Not set yet
  nvs_handle_t h;
  if (nvs_open("sound", NVS_READONLY, &h) != ESP_OK) return;        // Never saved yet
  SoundStore t;
  size_t n = sizeof(t);
  if (nvs_get_blob(h, "all", &t, &n) == ESP_OK && n == sizeof(t) && t.version == 1) {
    s = t;
  } else {                                                          // As separate values, from before
    storeOld = true;
    uint8_t on = 0;
    for (uint8_t i = 0; i < 3; i++) if (nvs_get_u8(h, oldKeys[2 + i], &on) == ESP_OK && on) s.output = i + 1;
    nvs_get_u8(h, "btvol", &s.level);
    n = 6;
    s.known = nvs_get_blob(h, "btaddr", s.address, &n) == ESP_OK && n == 6;
    n = 16;
    s.haveKey = s.known && nvs_get_blob(h, "btkey", s.key, &n) == ESP_OK && n == 16;
    n = sizeof(s.name);
    nvs_get_blob(h, "btname", s.name, &n);
  }
  nvs_close(h);
}

void SoundStoreSave() {
  nvs_handle_t h;
  if (nvs_open("sound", NVS_READWRITE, &h) != ESP_OK) return;
  if (nvs_set_blob(h, "all", &soundStore, sizeof(soundStore)) == ESP_OK) nvs_commit(h);
  else Serial.print("~sound settings not saved\n");
  nvs_close(h);
}

// Once: the separate values go when the new ones can be read
static void StoreTidy() {
  if (!storeOld) return;
  storeOld = false;
  nvs_handle_t h;
  if (nvs_open("sound", NVS_READWRITE, &h) != ESP_OK) return;
  for (uint8_t i = 0; i < 2; i++) nvs_erase_key(h, oldKeys[i]);     // Not used any more
  nvs_commit(h);
  SoundStore t;
  size_t n = sizeof(t);
  if (nvs_set_blob(h, "all", &soundStore, sizeof(soundStore)) == ESP_OK && nvs_commit(h) == ESP_OK && nvs_get_blob(h, "all", &t, &n) == ESP_OK && !memcmp(&t, &soundStore, sizeof(t))) {
    for (const char *key : oldKeys) nvs_erase_key(h, key);
    nvs_commit(h);
  }
  nvs_close(h);
}

void AudioLoad() {
  if (crash.magic != CRASH) {                                       // Power was off
    memset(&crash, 0, sizeof(crash));
    crash.magic = CRASH;
  }
  last = crash;
  set_arduino_panic_handler(NoteCrash, nullptr);
  esp_timer_handle_t watch;
  esp_timer_create_args_t how = {};
  how.callback = Watch;
  how.name = "watch";
  if (esp_timer_create(&how, &watch) == ESP_OK) esp_timer_start_periodic(watch, 1000000);
  SoundStoreLoad();
  StoreTidy();
  audioWifi = savedWifi = soundStore.output == 1;
  audioUsb = savedUsb = soundStore.output == 2;
  savedBt = soundStore.output == 3;
  audioBt = BtMode();
  const bool refused = savedBt && !audioBt;                         // It did not start with it
  AudioChoose(AudioOutput());                                       // One only
  if (refused) AudioSave();
}

uint8_t AudioOutput() {
  return audioBt ? 3 : audioUsb ? 2 : audioWifi ? 1 : 0;
}

String AudioText() {
  static const char *const names[] = {"", "Wi-Fi", "USB", "Bluetooth"};
  return AudioOutput() ? String(names[AudioOutput()]) : textUI(30);
}

void AudioChoose(uint8_t output) {
  audioWifi = output == 1;
  audioUsb = output == 2;
  audioBt = output == 3;
}

void AudioSave() {
  if (BtMode() && wifi) audioBt = false;                            // Wi-Fi was put on: both together do not fit
  if (audioWifi == savedWifi && audioUsb == savedUsb && audioBt == savedBt) return;
  savedWifi = audioWifi;
  savedUsb = audioUsb;
  savedBt = audioBt;
  soundStore.output = AudioOutput();
  SoundStoreSave();
}

bool AudioWanted() {
  return AUDIO_OUTPUTS > 1 && TEF == 102 && (audioWifi || audioUsb || BtMode());
}

// 48 kHz out of 42187.5 (times 256 / 225) or 40625 Hz (times 384 / 325), by a filter that also drops what is above
// the sound. The table has all the places between two samples that come up, so there is no rounding of the time
static const uint8_t TAPS = 16;

static void FeedUsb();

static uint32_t holdMemory = 0, holdNetwork = 0;                    // Longest time that nothing went out, ms, for want of memory or of room at the network
static uint16_t left = 0;                                           // How often a listener went, and the last reason
static int leftWhy = 0;

// Sound without delay: RTP, 16 bits at 48 kHz, in a small UDP packet as soon as there is some. What gets lost stays lost instead of holding
// up the rest. RTSP on the port of the WAV starts and stops it, so every player knows how. It only goes to the one that asks
struct Live {
  char text[600];                                                   // What it asks, up to an empty line
  uint8_t packet[12 + 4 * 300];
  uint16_t have = 0, port = 0, sequence = 0;
  uint32_t stamp = 0, heard = 0;
  int udp = -1;
  bool playing = false;
  ~Live() {
    if (udp >= 0) close(udp);
  }
};

struct Listener {
  NetworkClient client;
  Live *live = nullptr;
  ~Listener() {
    delete live;
  }
  uint32_t position, silentSince, silent;
  uint16_t phase, filled, sent;
  uint8_t place, number;
  bool started;
  uint32_t ip, wentAt, stuckSince;                                  // When something went out, and since when nothing does
  uint32_t missing;                                                 // Frames that got lost
  int16_t past[2][2 * TAPS];                                        // Twice, so that 16 in a row are always there
  int16_t out[600];

  // Blocks can get lost when a command takes long. A straight line in their place: hardly heard, and the time stays right
  bool Gap() {
    if (!missing) return false;
    const int32_t l = past[0][place], r = past[1][place];
    const int32_t n = min(missing, (uint32_t)400) + 1;
    Frame(l + (next[0] - l) / n, r + (next[1] - r) / n);
    missing--;
    return true;
  }
  // One block in: 9 or 10 frames out
  void Take(const uint8_t *b, uint32_t skipped) {
    // The number has 8 bits, so what was skipped here comes on top
    const uint8_t rest = b[0] - number - 1 - skipped;
    const uint32_t lost = min(skipped + (rest < 128 ? rest : 0), (uint32_t)2600);
    number = b[0];
    if (!started) warm = 16;
    if (b[18]) Nine(b);
    else for (uint8_t i = 0; i < 2 * AUDIO_FRAMES; i++) pcm[i / 2][i & 1] = Sample(b, i / 2, i & 1);
    frames = b[18] ? AUDIO_NINE : AUDIO_FRAMES;
    if (started && lost) {
      holds = true;
      missing = lost * frames;
      next[0] = pcm[0][0];
      next[1] = pcm[0][1];
      return;
    }
    started = true;
    if (b[18] && warm) warm--;                                      // Differences to something from before we came: 2 ms until that is forgotten
    else Add();
  }
  bool holds;
  int16_t next[2], pcm[AUDIO_FRAMES][2], was[2];
  uint8_t frames, warm;
  // 9 bits, see audio_patch.h. All in whole numbers and rounded as the tuner does it
  void Nine(const uint8_t *b) {
    const uint16_t low = b[16] << 8 | b[17];
    const int half = b[1] & AUDIO_SHORT ? 1 : 0;                    // Unknown: the middle
    for (uint8_t c = 0; c < 2; c++) {
      const int step = 64 >> (6 - min(b[1] >> (c ? 0 : 4) & 7, 6));  // Half a step of the 9 bits
      for (uint8_t i = 0; i < AUDIO_NINE; i++) {
        const int value = (int8_t)b[2 + 2 * i + c] * 4 + (low >> (13 - 2 * i - c) & 1) * 2 + half;
        pcm[i][c] = was[c] = constrain((was[c] * 15 >> 4) + value * step, -32768, 32767);   // Never around: it would not find back
      }
    }
  }
  static int16_t Sample(const uint8_t *b, uint8_t i, uint8_t side) {
    if (b[1] == AUDIO_MONO) return b[2 + 2 * i] << 8 | b[3 + 2 * i];
    return ((int8_t)b[2 + 2 * i + side] * 256) >> (b[1] >> (side ? 0 : 4) & 7);
  }
  void Add() {
    for (uint8_t i = 0; i < frames; i++) Frame(pcm[i][0], pcm[i][1]);
  }
  void Frame(int16_t l, int16_t r) {
    place = place ? place - 1 : TAPS - 1;                           // The newest first
    past[0][place] = past[0][place + TAPS] = l;
    past[1][place] = past[1][place + TAPS] = r;
    const bool fast = speed == 19200;
    const uint16_t up = fast ? 256 : 384;
    while (phase < up) {
      const int16_t *w = fast ? weights[phase] : weightsSlow[phase];
      for (uint8_t c = 0; c < 2; c++) {
        int32_t sum = 1 << 14;
        for (uint8_t k = 0; k < TAPS; k++) sum += w[k] * past[c][place + k];
        out[filled++] = constrain(sum >> 15, -32768, 32767);
      }
      phase += fast ? 225 : 325;
    }
    phase -= up;
  }
  // False when the listener is gone
  bool Send() {
    while (sent < 2 * filled) {
      // The network copies all it sends: leave some for the others, and let them have it when they ask
      // Not for ever: when it stays like that, with less to spare
      const size_t have = heap_caps_get_free_size(MALLOC_CAP_8BIT);
      static bool tight = false;
      if (have > audioTune[4] + 2000U) tight = false; else if (millis() - wentAt > 1500) tight = true;
      if (have < (tight || AudioBusWritten() - position > ringSize / 3U ? 9000U : audioTune[4]) || (memoryShort && (int32_t)(millis() - memoryShort) < 300)) {
        holdMemory = max(holdMemory, (uint32_t)(millis() - wentAt));
        return !stuckSince || millis() - stuckSince < 10000;
      }
      memoryShort = 0;
      const int n = send(client.fd(), (uint8_t *)out + sent, 2 * filled - sent, MSG_DONTWAIT);
      if (n < 0) {
        leftWhy = errno;
        holdNetwork = max(holdNetwork, (uint32_t)(millis() - wentAt));
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != ENOMEM && errno != ENOBUFS) return false;
        if (!stuckSince) stuckSince = max(1UL, millis());                 // Went away without a word: what waits for it is given back
        return millis() - stuckSince < 10000;
      }
      stuckSince = 0;
      wentAt = millis();
      sent += n;
    }
    filled = sent = 0;
    return true;
  }
  // What came in since the last time. False when that is nothing
  bool Fill() {
    uint8_t b[AUDIO_BLOCK];
    while (filled < 560) {
      if (Gap()) continue;
      if (holds) {
        Add();
        holds = false;
      } else {
        const uint32_t from = position;
        if (!AudioBusRead(position, b)) break;
        Take(b, position - from - 1);
      }
    }
    if (filled) {
      silentSince = millis();
      silent = 0;
      return true;
    }
    // Nothing for a while (AM, another patch): silence, or the player gives up
    const uint32_t away = millis() - silentSince;
    if (heap_caps_get_free_size(MALLOC_CAP_8BIT) < 9000) return false;
    if (away < 100 || (away - 100) * 48 < silent + 280) return false;
    memset(out, 0, 1120);
    filled = 560;
    silent += 280;
    return true;
  }
  // One request to the live sound. False when it is over
  bool Answer(char *ask) {
    const char *number = strcasestr(ask, "\nCSeq:");
    const int turn = number ? atoi(number + 6) : 0;
    const String here = client.localIP().toString();
    char body[200] = "", more[200] = "";
    const char *result = "200 OK";
    if (!strncmp(ask, "OPTIONS ", 8)) {
      strcpy(more, "Public: OPTIONS, DESCRIBE, SETUP, PLAY, PAUSE, TEARDOWN, GET_PARAMETER\r\n");
    } else if (!strncmp(ask, "DESCRIBE ", 9)) {
      snprintf(body, sizeof(body), "v=0\r\no=- 1 1 IN IP4 %s\r\ns=TEF6686\r\nc=IN IP4 0.0.0.0\r\nt=0 0\r\na=control:*\r\nm=audio 0 RTP/AVP 96\r\na=rtpmap:96 L16/48000/2\r\na=control:sound\r\n", here.c_str());
      snprintf(more, sizeof(more), "Content-Base: rtsp://%s:%u/\r\nContent-Type: application/sdp\r\nContent-Length: %u\r\n", here.c_str(), AUDIO_PORT, (unsigned)strlen(body));
    } else if (!strncmp(ask, "SETUP ", 6)) {
      const char *port = strcasestr(ask, "client_port=");
      const long to = port ? strtol(port + 12, nullptr, 10) : 0;
      if (to < 1024 || to > 65535) {
        result = "461 Unsupported Transport";                       // Over TCP: that is what the WAV is for
      } else {
        if (live->udp < 0) {
          live->udp = socket(AF_INET, SOCK_DGRAM, 0);
          sockaddr_in own = {};
          own.sin_family = AF_INET;
          own.sin_port = htons(5004);                               // The one that the player opens its firewall for
          const int again = 1;
          setsockopt(live->udp, SOL_SOCKET, SO_REUSEADDR, &again, sizeof(again));
          if (live->udp < 0 || bind(live->udp, (sockaddr *)&own, sizeof(own)) < 0) return false;
        }
        live->port = to;
        snprintf(more, sizeof(more), "Transport: RTP/AVP;unicast;client_port=%ld-%ld;server_port=5004-5005\r\nSession: 1;timeout=60\r\n", to, to + 1);
      }
    } else if (!strncmp(ask, "PLAY ", 5)) {
      if (live->port) {
        if (!live->playing) {
          position = AudioBusWritten();
          started = holds = false;
          missing = filled = 0;
        }
        live->playing = true;
        strcpy(more, "Session: 1;timeout=60\r\nRange: npt=now-\r\n");
      } else {
        result = "455 Method Not Valid in This State";
      }
    } else if (!strncmp(ask, "PAUSE ", 6)) {
      live->playing = false;
      strcpy(more, "Session: 1\r\n");
    } else if (strncmp(ask, "GET_PARAMETER ", 14) && strncmp(ask, "SET_PARAMETER ", 14) && strncmp(ask, "TEARDOWN ", 9)) {
      result = "501 Not Implemented";
    }
    char out[520];
    const int n = snprintf(out, sizeof(out), "RTSP/1.0 %s\r\nCSeq: %d\r\n%s\r\n%s", result, turn, more, body);
    return send(client.fd(), out, min(n, (int)sizeof(out) - 1), MSG_DONTWAIT) == n && strncmp(ask, "TEARDOWN ", 9);
  }
  bool Listen() {
    const int n = recv(client.fd(), live->text + live->have, sizeof(live->text) - 1 - live->have, MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return millis() - live->heard < (live->playing ? 130000 : 10000);   // It has to give a sign now and then
    if (n <= 0) return false;
    live->have += n;
    live->text[live->have] = 0;
    live->heard = millis();
    while (char *end = strstr(live->text, "\r\n\r\n")) {
      end[2] = 0;
      if (!Answer(live->text)) return false;
      const uint16_t used = end + 4 - live->text;
      live->have -= used;
      memmove(live->text, live->text + used, live->have + 1);
    }
    return live->have < sizeof(live->text) - 1;
  }
  void Throw() {                                                    // All there is, never waits
    uint8_t *const p = live->packet;
    const uint16_t frames = min(filled / 2, 300);
    const uint8_t head[12] = {0x80, 96, (uint8_t)(live->sequence >> 8), (uint8_t)live->sequence, (uint8_t)(live->stamp >> 24), (uint8_t)(live->stamp >> 16), (uint8_t)(live->stamp >> 8), (uint8_t)live->stamp, 'T', 'E', 'F', '6'};
    memcpy(p, head, 12);
    for (uint16_t i = 0; i < 2 * frames; i++) {
      p[12 + 2 * i] = out[i] >> 8;
      p[13 + 2 * i] = out[i];
    }
    live->sequence++;
    live->stamp += frames;
    filled = sent = 0;
    if (heap_caps_get_free_size(MALLOC_CAP_8BIT) < 9000 || (memoryShort && (int32_t)(millis() - memoryShort) < 300)) return;   // The others first
    memoryShort = 0;
    sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(live->port);
    to.sin_addr.s_addr = ip;
    if (sendto(live->udp, p, 12 + 4 * frames, MSG_DONTWAIT, (sockaddr *)&to, sizeof(to)) > 0) wentAt = millis();
  }
  // As much as goes out now
  bool Feed() {
    if (live) {
      if (!Listen()) return false;
      // 5 ms in one packet: smaller ones are too many for the network. When there is no sound at all, Fill() makes silence
      while (live->playing && (AudioBusWritten() - position >= 27 || millis() - silentSince > 100) && Fill()) Throw();
      return true;
    }
    for (;;) {
      if (usbActive) FeedUsb();                                     // Its buffer is small
      if (!Send()) return false;
      if (filled || !Fill()) return true;
    }
  }
};

// For Bluetooth, which has its own task
bool AudioPull(int16_t *pcm) {
  static Listener *l = nullptr;
  static uint16_t have = 0;
  static uint32_t last = 0;
  if (!l && !(l = new (std::nothrow) Listener())) return false;
  if (!last || (int32_t)(millis() - last) > 500) {                  // It was away: go on with what comes next. Signed, last can be 1 ms ahead
    l->position = AudioBusWritten();
    l->started = false;
    l->holds = false;
    l->missing = l->silent = 0;
    l->silentSince = millis();
    l->filled = l->sent = have = 0;
  }
  last = millis() | 1;
  while (have < 256) {
    if (l->sent == l->filled) {
      l->sent = l->filled = 0;
      if (!l->Fill()) return false;
    }
    const uint16_t n = min(256 - have, l->filled - l->sent);
    memcpy(pcm + have, l->out + l->sent, 2 * n);
    l->sent += n;
    have += n;
  }
  have = 0;
  if (radio.mute) memset(pcm, 0, 512);                              // The squelch, as on the speaker
  return true;
}

// One listener: a second one takes too much of the memory
static Listener *listener = nullptr;

static void Leave() {
  if (!listener) return;
  left++;
  listener->client.stop();
  delete listener;
  listener = nullptr;
  listeners = 0;
  memoryHeld = false;
}

// Never waits for anybody, or a connection that sends nothing would stop the sound. True when one was dealt with and there may be another
static bool Welcome(NetworkServer &server) {
  static NetworkClient guest;
  static uint32_t since;
  static uint16_t read;
  static uint8_t ends;                                              // Line ends in a row: two end the request
  static char first;
  if (guest.fd() < 0) {
    guest = server.accept();
    if (guest.fd() < 0) return false;
    since = millis();
    read = ends = 0;
  }
  const int fd = guest.fd();
  bool bad = heap_caps_get_free_size(MALLOC_CAP_8BIT) < 7000;       // Listeners come after the radio itself
  bool talks = false;                                               // RTSP: Listen() reads it
  while (!bad && ends < 2) {
    char text[64];
    if (!read && recv(fd, text, 1, MSG_DONTWAIT | MSG_PEEK) == 1 && (text[0] == 'O' || text[0] == 'D')) {
      talks = true;
      first = 'O';
      break;
    }
    const int n = recv(fd, text, sizeof(text), MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && millis() - since < 1000) return false;
    if (n <= 0 || read > 4000) {
      bad = true;
      break;
    }
    if (!read) first = text[0];
    if (first != 'G' && first != 'H') {
      bad = true;
      break;
    }
    read += n;
    for (int i = 0; i < n && ends < 2; i++) {
      if (text[i] == '\n') ends++; else if (text[i] != '\r') ends = 0;
    }
  }
  NetworkClient c = guest;
  guest = NetworkClient();
  static const char hello[] = "HTTP/1.1 200 OK\r\nContent-Type: audio/wav\r\nCache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n";
  static const char busy[] = "HTTP/1.1 503 Busy\r\nConnection: close\r\n\r\n";
  static const uint8_t wav[44] = {'R', 'I', 'F', 'F', 0xFF, 0xFF, 0xFF, 0x7F, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0,
                                  0x80, 0xBB, 0, 0, 0, 0xEE, 2, 0, 4, 0, 16, 0, 'd', 'a', 't', 'a', 0xDB, 0xFF, 0xFF, 0x7F};   // 48 kHz, 16 bits, stereo
  if (!bad && first == 'H') {                                       // HEAD
    send(fd, hello, sizeof(hello) - 1, MSG_DONTWAIT);
    bad = true;
  }
  const uint32_t ip = bad ? 0 : (uint32_t)c.remoteIP();
  // The same player again, or the one before does not take anything any more. Others do not get to push a listener off
  if (!bad && listener && listener->ip != ip && millis() - listener->wentAt < 3000) {
    if (!talks) send(fd, busy, sizeof(busy) - 1, MSG_DONTWAIT);
    bad = true;
  }
  if (!bad) {
    Leave();
    listener = new (std::nothrow) Listener();
    if (listener && talks) {
      listener->live = new (std::nothrow) Live();
      if (listener->live) {
        listener->live->heard = millis();
      } else {
        delete listener;
        listener = nullptr;
      }
    }
    bad = !listener;
  }
  if (bad) {
    c.stop();
    return true;
  }
  c.setNoDelay(true);
  if (!talks) {
    send(fd, hello, sizeof(hello) - 1, MSG_DONTWAIT);
    send(fd, wav, sizeof(wav), MSG_DONTWAIT);
  }
  listener->client = c;
  listener->ip = ip;
  listener->wentAt = listener->silentSince = millis();
  listener->position = AudioBusWritten();
  listeners = 1;
  memoryHeld = true;
  return true;
}

// On the USB port the sound goes between the lines of XDR-GTK or RDS Spy, for the program that takes them apart:
// F5 5F, 0 or 1 for the speed (and 2 for blocks with 9 bits), count, 4 blocks, sum of all from the speed on. The text has no F5 in it
static void FeedUsb() {
  static uint8_t f[5 + 4 * AUDIO_BYTES], count = 0;
  if (usbAgain >= 0) {                                              // On from there, as far as it is still in memory
    const uint8_t back = count - usbAgain;
    usbAgain = -1;
    if (back < 128 && AudioBusWritten() - usbPosition + 4 * back + 40 < ringSize) {
      usbPosition -= 4 * back;
      count -= back;
    }
  }
  while (AudioBusWritten() - usbPosition >= 4 && Serial.availableForWrite() >= (int)sizeof(f)) {
    f[0] = 0xF5;
    f[1] = 0x5F;
    f[2] = speed != 19200;
    f[3] = count++;
    for (uint8_t i = 0; i < 4; i++) {
      uint8_t b[AUDIO_BLOCK];
      if (!AudioBusRead(usbPosition, b)) return;
      memcpy(f + 4 + i * AUDIO_BYTES, b, AUDIO_BYTES);
      if (b[18]) f[2] |= 2;
    }
    uint8_t sum = 0;
    for (uint8_t i = 2; i < sizeof(f) - 1; i++) sum = sum * 3 + f[i];
    f[sizeof(f) - 1] = sum;
    Serial.write(f, sizeof(f));
  }
}

static void Task(void *) {
  NetworkServer server(AUDIO_PORT);
  bool open = false;
  for (;;) {
    const bool on = audioWifi && serving;
    if (on != open) {
      if (on) {
        server.begin();
        server.setNoDelay(true);
      } else {
        server.end();
      }
      open = on;
    }
    for (uint8_t i = 0; open && i < 4 && Welcome(server); i++) {}
    if (listener && (!open || !listener->Feed())) Leave();
    if (usbActive) FeedUsb();
    vTaskDelay(pdMS_TO_TICKS(listeners || usbActive ? 4 : 50));
  }
}

// From the main loop: another patch when the setting or the band changed, and the reading only while somebody listens
bool speakerTest = false;                                           // ~Bq

void AudioLoop() {
  loopBeat = millis() | 1;
  static uint32_t noted = 0;
  if (millis() - noted > 50) {
    noted = millis();
    crash.free = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    crash.least = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
    crash.uptime = noted;
  }
  static bool with = false;
  static uint32_t asked = 0;
  if (TEF != 102) return;
  serving = wifi && WiFi.status() == WL_CONNECTED;
  if (testMenu && (int32_t)(millis() - testMenu) > 4000) {
    testMenu = 0;
    TestView(2);
    Serial.print("~menu closed\n");
  }
  if (!(menu && menuopen && menupage == AUDIOSETTINGS && menuoption == ITEM10)) BtList(false);
  else if (BtListChanged()) {
    ShowBtList();
    if (testMenu) Serial.printf("~list %s\n", BtListText().c_str());
  }
  if (speakerOff != (BtConnected() || speakerTest)) {
    speakerOff = !speakerOff;
    if (radio.mute) radio.setMute(); else radio.setUnMute();
  }
  if (menu) {                                                       // The settings apply when the menu closes
    usbBeat = millis();                                             // Nobody reads the port meanwhile
    return;
  }
  if (audioBt != BtMode()) {                                        // Only a start gives the memory to the one or the other
    StoreFrequency();
    delay(100);
    ESP.restart();
  }
  AudioUsbCheck();
  const bool wanted = AudioWanted();
  if (wanted && !task && !BtMode() && xTaskCreatePinnedToCore(Task, "sound", 4096, nullptr, 3, &task, 0) != pdPASS) task = nullptr;
  if (wanted != with) {
    with = wanted;
    if (band == BAND_FM) radio.SetFreq(frequency, radio.getKHz(frequency));   // Loads the patch with or without the sound
    else if (band == BAND_OIRT) radio.SetFreq(frequency_OIRT, radio.getKHz(frequency_OIRT));
    else if (band == BAND_AIR) radio.SetFreqAIR(frequency_AIR);
    else radio.SetFreqAM(frequency_AM);
  }
  const bool run = wanted && radio.soundPatch() && (listeners || usbActive || audioBtActive);
  static uint32_t tried = 0;
  if (run != AudioBusActive() && (!run || millis() - tried > 1000)) {   // Not all the time when there is no memory
    tried = millis();
    Tuner_Lock();
    if (run) {
      if (const uint16_t s = Tuner_Audio_Speed()) speed = s;
      usbPosition = AudioBusWritten();
      AudioBusNine(Tuner_Audio_Nine());
      AudioBusStart();
    } else {
      AudioBusStop();
    }
    Tuner_Unlock();
    if (serving) WiFi.setSleep(!run);                               // Asleep it holds the sound up for 0.1 s and more
  }
  if (!listeners && !usbActive && !audioBtActive && ring) AudioBusFree();                // Nobody listens: a new listener starts at what comes next, so it does not read there yet
  if (run && millis() - asked >= 500) {                             // It depends on the frequency
    asked = millis();
    if (const uint16_t s = Tuner_Audio_Speed()) speed = s;
    blockTime = (nine ? 2655U : 3034U) * 19200 / speed;
  }
}

void AudioUsbCommand(const char *command) {
  switch (command[0]) {
    case 'A': {
      const uint32_t baud = strtoul(command + 1, nullptr, 10);
      if (!audioUsb || TEF != 102 || baud < 1000000 || baud > 2000000) {
        Serial.print("~N\n");                                       // Off in the menu
        break;
      }
      Serial.print("~A\n");
      Serial.flush();
      delay(5);
      Serial.setDebugOutput(false);                                 // Messages of the drivers would break the frames
      Serial.updateBaudRate(baud);
      usbPosition = AudioBusWritten();
      usbBeat = millis();
      usbActive = true;
    } break;
    case '?':                                                       // For a look from the PC
      Serial.printf("~run %d listeners %u usb %d speed %u blocks %u early %u lost %u errors %u overflow %u late %u stuck %u missed %u pauses %u time %u longest %u ring %u heap %u min %u largest %u iram %u stack %u left %u why %d waits %u failed %u gone %u holdmem %u holdnet %u rssi %d short %u\n", AudioBusActive(), listeners, usbActive, speed,
                    (unsigned)audioStats.blocks, (unsigned)audioStats.early, (unsigned)audioStats.lost, (unsigned)audioStats.errors, (unsigned)audioStats.overflow, (unsigned)audioStats.late, (unsigned)audioStats.stuck, (unsigned)audioStats.missed, (unsigned)pauses, (unsigned)pausedTime, (unsigned)longest, ringSize,
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), (unsigned)heap_caps_get_free_size(MALLOC_CAP_EXEC), task ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0, left, leftWhy, (unsigned)memoryWaits, (unsigned)memoryFailed, (unsigned)memoryGone, (unsigned)holdMemory, (unsigned)holdNetwork, WiFi.RSSI(), (unsigned)audioStats.shorts);
      holdMemory = holdNetwork = 0;
      longest = 0;
      break;
    case '!':                                                       // The last commands before the tuner stopped
      Serial.printf("~lines %u state %08X\n", (unsigned)stuckLines, (unsigned)stuckState);
      PrintCrash();
      for (uint32_t i = holeCount > 8 ? holeCount - 8 : 0; i < holeCount; i++) {
        const Hole &h = holes[i % 8];
        Serial.printf("~hole %u at %u lost %u behind %d quiet %u pause %u before %u burst %u stall %u before %u pc %08X from %08X\n", (unsigned)i, (unsigned)h.at, (unsigned)h.jump, (int)h.behind, (unsigned)h.sinceTake, (unsigned)h.pause, (unsigned)h.sinceResume, (unsigned)h.pauses, (unsigned)h.stall, (unsigned)h.sinceStall, (unsigned)h.pc, (unsigned)h.from & 0x3FFFFFFF | 0x40000000);
      }
      Tuner_BlackBox();
      break;
    case '=': {
      unsigned place, value;
      if (sscanf(command + 1, "%u,%u", &place, &value) == 2 && place < 11) audioTune[place] = value;
      Serial.print("~tune");
      for (uint8_t i = 0; i < 11; i++) Serial.printf(" %u", audioTune[i]);
      Serial.print("\n");
    } break;
    case 'V':                                                       // For tests: opens what else takes memory, as the keys do
      TestView(atoi(command + 1));
      Serial.printf("~V free %u waits %u failed %u\n", (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT), (unsigned)memoryWaits, (unsigned)memoryFailed);
      break;
    case 'O':                                                       // As in the menu: 0 off, 1 Wi-Fi, 2 USB, 3 Bluetooth
      if (command[1] >= '0' && command[1] < '0' + AUDIO_OUTPUTS) {
        AudioChoose(command[1] - '0');
        AudioSave();
        Serial.printf("~O%u\n", AudioOutput());
        Serial.flush();
        StoreFrequency();
        ESP.restart();                                              // The port gets its size at the start
      }
      Serial.printf("~O%u\n", AudioOutput());
      break;
    case 'B':
      BtCommand(command + 1);
      break;
    case 'U':
      UpdateOverUsb(command + 1);
      break;
    case 'R':
      usbAgain = atoi(command + 1) & 255;
      break;
    case 'H':
      usbBeat = millis();
      break;
    case 'Z':
      usbBeat = millis() - 10000;
      break;
  }
}

void AudioUsbCheck() {
  if (!usbActive || (audioUsb && millis() - usbBeat < 4000)) return;
  usbActive = false;
  delay(20);                                                        // The task may be writing
  Serial.flush();
  Serial.updateBaudRate(USBmode ? 19200 : 115200);
  Serial.setDebugOutput(true);
}

bool AudioUsbActive() {
  return usbActive;
}
