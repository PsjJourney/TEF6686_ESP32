#include "settings_storage.h"

#include <Arduino.h>
#include <EEPROM.h>
#include <nvs.h>
#include <esp_partition.h>
#include <stdlib.h>

static void ReportSettingsSpace() {
  const esp_partition_t* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs");
  nvs_stats_t stats;
  if (part && nvs_get_stats("nvs", &stats) == ESP_OK) {
    Serial.printf("[settings] NVS bytes=%u used_entries=%u free_entries=%u\n",
                  static_cast<unsigned>(part->size), static_cast<unsigned>(stats.used_entries),
                  static_cast<unsigned>(stats.free_entries));
  }
}

bool BeginSettings(size_t size) {
  ReportSettingsSpace();
  if (!EEPROM.begin(size) || EEPROM.length() != size) {
    Serial.println("[settings] EEPROM initialization failed; defaults will not be written");
    return false;
  }

  nvs_handle_t handle;
  esp_err_t err = nvs_open("eeprom", NVS_READONLY, &handle);
  if (err != ESP_OK) {
    Serial.printf("[settings] NVS open failed: %s\n", esp_err_to_name(err));
    return false;
  }

  uint8_t* stored = static_cast<uint8_t*>(malloc(size));
  if (!stored) {
    nvs_close(handle);
    Serial.println("[settings] Not enough memory to verify stored settings");
    return false;
  }
  size_t storedSize = size;
  err = nvs_get_blob(handle, "eeprom", stored, &storedSize);
  nvs_close(handle);
  bool valid = err == ESP_OK && storedSize == size;
  if (valid) {
    for (size_t i = 0; i < size; ++i) {
      if (stored[i] != EEPROM.readByte(i)) {
        valid = false;
        break;
      }
    }
  }
  free(stored);
  if (!valid) {
    Serial.printf("[settings] NVS read verification failed: %s, size=%u; defaults will not be written\n",
                  esp_err_to_name(err), static_cast<unsigned>(storedSize));
  }
  return valid;
}

bool CommitSettings(const char* reason, bool reportSuccess) {
  // A failed commit leaves the EEPROM buffer dirty. Retry once, preserving that
  // buffer for a later save if storage remains unavailable.
  for (uint8_t attempt = 1; attempt <= 2; ++attempt) {
    if (EEPROM.commit()) {
      if (reportSuccess) Serial.printf("[settings] %s saved\n", reason);
      return true;
    }
    Serial.printf("[settings] %s save failed (attempt %u/2)\n", reason, attempt);
  }
  ReportSettingsSpace();
  return false;
}
