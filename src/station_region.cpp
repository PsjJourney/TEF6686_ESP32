#include "station_lookup.h"
#include <nvs.h>
#include <cstring>

static int selected = 0;
static bool ready = false;

static bool readRegion(int& index) {
  nvs_handle_t handle;
  esp_err_t err = nvs_open("station", NVS_READONLY, &handle);
  if (err == ESP_ERR_NVS_NOT_FOUND) { index = 0; return true; }
  if (err != ESP_OK) return false;
  char key[STATION_REGION_BYTES]{};
  size_t size = sizeof(key);
  err = nvs_get_str(handle, "region", key, &size);
  nvs_close(handle);
  if (err == ESP_ERR_NVS_NOT_FOUND) { index = 0; return true; }
  if (err != ESP_OK || !size || size > sizeof(key) || key[size - 1] != '\0') return false;
  index = StationRegionIndex(key);
  return index >= 0;
}

bool BeginStationRegion() {
  ready = readRegion(selected);
  return ready;
}
bool StationRegionReady() { return ready; }
const char* StationRegion() { return StationRegionKey(selected); }

bool SaveStationRegion(const char* key) {
  const int index = StationRegionIndex(key);
  if (index < 0 || !ready) return false;
  if (index == selected) return true;
  nvs_handle_t handle;
  if (nvs_open("station", NVS_READWRITE, &handle) != ESP_OK) return false;
  esp_err_t err = nvs_set_str(handle, "region", key);
  if (err == ESP_OK) err = nvs_commit(handle);
  nvs_close(handle);
  // Reopen storage to confirm what survived, including when a write reports failure.
  // Never claim success or display a new selection solely from the requested value.
  ready = readRegion(selected);
  return ready && selected == index && err == ESP_OK;
}

bool ResetStationRegion() {
  nvs_handle_t handle;
  if (nvs_open("station", NVS_READWRITE, &handle) != ESP_OK) { ready = false; return false; }
  esp_err_t err = nvs_erase_key(handle, "region");
  if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  if (err == ESP_OK) err = nvs_commit(handle);
  nvs_close(handle);
  ready = readRegion(selected);
  return ready && selected == 0 && err == ESP_OK;
}

StationMatch MatchStation(uint32_t hz) {
  return ready ? FindCatalogStation(selected, hz) : StationMatch{"", false};
}
