// New firmware over the USB port, without the BOOT button. There is room for one firmware only, so it overwrites itself: this runs from
// the memory with everything else stopped, and ends in a restart. If it is cut off the radio needs the BOOT button once, like for any
// other flash. Every sector: A5, number (2), 4096 bytes, CRC32 (4) -> K, or the letter of what went wrong. 5A ends.
#include "bt.h"
#include "update.h"
#include <Arduino.h>
#if CONFIG_IDF_TARGET_ESP32
#include <WiFi.h>
#include <esp_flash.h>
#include <esp_flash_internal.h>
#include <esp_private/cache_utils.h>
#include <esp_ota_ops.h>
#include <esp_rom_crc.h>
#include <esp_rom_sys.h>
#include <hal/uart_ll.h>
#include <soc/timer_group_reg.h>
#include <soc/rtc_cntl_reg.h>
#include "audio.h"
#include "Tuner_Interface.h"

static const uint32_t SECTOR = 4096;
static uint8_t *room;
static uint32_t base, sectors, checkOnly;

static bool IRAM_ATTR __attribute__((noinline)) Get(uint8_t *to, uint32_t n, uint32_t ms) {
  while (n--) {
    const uint32_t since = esp_cpu_get_cycle_count();
    while (!uart_ll_get_rxfifo_len(&UART0)) {
      if (esp_cpu_get_cycle_count() - since > ms * 240000) return false;
    }
    uart_ll_read_rxfifo(&UART0, to++, 1);
  }
  return true;
}

static void IRAM_ATTR __attribute__((noinline)) Answer(uint8_t c) {
  uart_ll_write_txfifo(&UART0, &c, 1);
  while (!uart_ll_is_tx_idle(&UART0)) {}
}

static uint8_t IRAM_ATTR __attribute__((noinline)) OneSector() {
  uint8_t number[2], crc[4], part[256];
  if (!Get(number, 2, 200) || !Get(room, SECTOR, 200) || !Get(crc, 4, 200)) return 0x54;            // T: too short
  const uint32_t n = number[0] | number[1] << 8;
  if (esp_rom_crc32_le(0, room, SECTOR) != (uint32_t)(crc[0] | crc[1] << 8 | crc[2] << 16 | crc[3] << 24)) return 0x43;   // C
  if (n >= sectors) return 0x52;                                    // R
  if (checkOnly) return 0x4B;
  const uint32_t at = base + n * SECTOR;
  if (esp_flash_erase_region(esp_flash_default_chip, at, SECTOR) != ESP_OK) return 0x45;            // E
  if (esp_flash_write(esp_flash_default_chip, room, at, SECTOR) != ESP_OK) return 0x57;             // W
  for (uint32_t i = 0; i < SECTOR; i += sizeof(part)) {
    if (esp_flash_read(esp_flash_default_chip, part, at + i, sizeof(part)) != ESP_OK) return 0x46;  // F
    for (uint32_t k = 0; k < sizeof(part); k++) if (part[k] != room[i + k]) return 0x56;            // V
  }
  return 0x4B;
}

static void IRAM_ATTR __attribute__((noinline)) Work() {
  spi_flash_disable_interrupts_caches_and_other_cpu();             // From here on only code in the memory
  XTOS_SET_INTLEVEL(3);
  esp_flash_app_disable_os_functions(esp_flash_default_chip);
  uint32_t idle = 0, wrote = 0;
  uint8_t c;
  for (;;) {
    REG_WRITE(RTC_CNTL_WDTFEED_REG, RTC_CNTL_WDT_FEED);
    if (!Get(&c, 1, 1000)) {
      if (!wrote && ++idle > 10) esp_rom_software_reset_system();   // Nobody there and the old firmware is still whole
      continue;
    }
    idle = 0;
    if (c == 0x5A) {
      Answer(0x44);
      esp_rom_software_reset_system();
    }
    if (c != 0xA5) continue;
    const uint8_t result = OneSector();
    if (!checkOnly && result != 0x54 && result != 0x43 && result != 0x52) wrote = 1;
    if (result != 0x4B) while (Get(&c, 1, 30)) {}
    Answer(result);
  }
}

void UpdateOverUsb(const char *arguments) {
  unsigned count = 0, check = 1;
  const esp_partition_t *app = esp_ota_get_running_partition();
  if (sscanf(arguments, "%u,%u", &count, &check) != 2 || !app || !count || count > app->size / SECTOR) {
    Serial.print("~U no\n");
    return;
  }
  Tuner_Lock();                                                     // For good: nothing uses the tuner any more
  AudioBusStop();
  WiFi.mode(WIFI_OFF);
  BtStop();
  delay(200);
  room = (uint8_t *)heap_caps_malloc(SECTOR, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!room) {
    Serial.print("~U no memory\n");
    Tuner_Unlock();
    return;
  }
  base = app->address;
  sectors = count;
  checkOnly = check;
  Serial.print("~U ok\n");
  Serial.flush();
  Serial.updateBaudRate(2000000);
  delay(20);
  while (Serial.available()) Serial.read();
  uart_ll_disable_intr_mask(&UART0, 0xFFFFFFFF);
  esp_flash_app_disable_protect(true);
  // The watchdogs would end this
  REG_WRITE(TIMG_WDTWPROTECT_REG(0), 0x50D83AA1);
  REG_WRITE(TIMG_WDTCONFIG0_REG(0), 0);
  REG_WRITE(TIMG_WDTWPROTECT_REG(1), 0x50D83AA1);
  REG_WRITE(TIMG_WDTCONFIG0_REG(1), 0);
  REG_WRITE(RTC_CNTL_WDTWPROTECT_REG, 0x50D83AA1);
  REG_WRITE(RTC_CNTL_WDTCONFIG0_REG, 0);
  // But one of them stays, so that the radio starts again by itself when something here fails
  REG_WRITE(RTC_CNTL_WDTCONFIG1_REG, 15 * 150000);
  REG_WRITE(RTC_CNTL_WDTFEED_REG, RTC_CNTL_WDT_FEED);
  REG_WRITE(RTC_CNTL_WDTCONFIG0_REG, RTC_CNTL_WDT_EN | 4 << RTC_CNTL_WDT_STG0_S | 7 << RTC_CNTL_WDT_SYS_RESET_LENGTH_S | 7 << RTC_CNTL_WDT_CPU_RESET_LENGTH_S);
  Work();
}
#else                                                               // Another chip has other watchdogs and another flash layout: esptool does it there
void UpdateOverUsb(const char *) { Serial.print("~U no\n"); }
#endif
