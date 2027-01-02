#include <string>
#include <cassert>
#include <cstring>
#include <optional>
#include <iostream>
#include "nvs.h"
#include "station_lookup.h"
#include "web_context.h"
#include "webremote.h"

WebServerMock webserver;
static std::optional<std::string> disk, pending;
static bool exists = false, opened = false;
static bool failOpen = false, failRead = false, failSet = false, failCommit = false;
static bool commitDespiteError = false, badTerminator = false;
static unsigned writes = 0, commits = 0;
static int accessMode;

esp_err_t nvs_open(const char* ns, int mode, nvs_handle_t* h) {
  assert(!strcmp(ns, "station") && !opened);
  if (failOpen) return ESP_FAIL;
  if (!exists && mode == NVS_READONLY) return ESP_ERR_NVS_NOT_FOUND;
  exists = true; opened = true; accessMode = mode; *h = 1; pending = disk;
  return ESP_OK;
}
esp_err_t nvs_get_str(nvs_handle_t h, const char* key, char* out, size_t* size) {
  assert(opened && h == 1 && !strcmp(key, "region") && accessMode == NVS_READONLY);
  if (failRead) return ESP_FAIL;
  if (!disk) return ESP_ERR_NVS_NOT_FOUND;
  if (*size < disk->size() + 1) return ESP_ERR_NVS_INVALID_LENGTH;
  *size = disk->size() + 1;
  memcpy(out, disk->c_str(), *size);
  if (badTerminator) out[*size - 1] = 'x';
  return ESP_OK;
}
esp_err_t nvs_set_str(nvs_handle_t h, const char* key, const char* value) {
  assert(opened && h == 1 && accessMode == NVS_READWRITE && !strcmp(key, "region"));
  ++writes;
  if (failSet) return ESP_FAIL;
  pending = value; return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle_t h, const char* key) {
  assert(opened && h == 1 && accessMode == NVS_READWRITE && !strcmp(key, "region"));
  ++writes;
  if (failSet) return ESP_FAIL;
  if (!pending) return ESP_ERR_NVS_NOT_FOUND;
  pending.reset(); return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) {
  assert(opened && h == 1 && accessMode == NVS_READWRITE); ++commits;
  if (!failCommit || commitDespiteError) disk = pending;
  return failCommit ? ESP_FAIL : ESP_OK;
}
void nvs_close(nvs_handle_t h) { assert(opened && h == 1); opened = false; }

int main() {
  const char* suzhou = "[\"江苏\",\"苏州市\"]";
  const char* shanghai = "[\"上海\"]";
  assert(BeginStationRegion() && StationRegionReady());
  assert(!*StationRegion() && writes == 0 && commits == 0);
  assert(MatchStation(103700000).ambiguous);
  assert(!SaveStationRegion(nullptr) && !SaveStationRegion("bad"));
  assert(SaveStationRegion("") && writes == 0);
  assert(SaveStationRegion(suzhou) && writes == 1 && commits == 1);
  assert(!strcmp(MatchStation(102800000).name, "苏州都市音乐广播"));
  assert(SaveStationRegion(suzhou) && writes == 1); // No flash wear on unchanged settings.
  assert(BeginStationRegion() && !strcmp(StationRegion(), suzhou));

  failOpen = true;
  assert(!SaveStationRegion(shanghai) && !strcmp(StationRegion(), suzhou));
  failOpen = false; failSet = true;
  assert(!SaveStationRegion(shanghai) && commits == 1 && StationRegionReady());
  assert(!strcmp(StationRegion(), suzhou));
  failSet = false; failCommit = true;
  assert(!SaveStationRegion(shanghai) && !strcmp(StationRegion(), suzhou));
  commitDespiteError = true;
  assert(!SaveStationRegion(shanghai)); // Error must not be reported as confirmed success.
  assert(!strcmp(StationRegion(), shanghai)); // Readback reflects what actually persisted.
  failCommit = false; commitDespiteError = false;
  failRead = true;
  assert(!SaveStationRegion(suzhou) && !StationRegionReady());
  assert(!*MatchStation(102800000).name && !MatchStation(103700000).ambiguous);
  failRead = false;
  assert(BeginStationRegion() && !strcmp(StationRegion(), suzhou));

  disk = "unknown region"; assert(!BeginStationRegion());
  disk = std::string(200, 'x'); assert(!BeginStationRegion());
  disk = suzhou; badTerminator = true; assert(!BeginStationRegion());
  badTerminator = false; assert(BeginStationRegion());
  failCommit = true; assert(!ResetStationRegion() && !strcmp(StationRegion(), suzhou));
  failCommit = false;
  assert(ResetStationRegion() && !*StationRegion() && !disk);
  assert(BeginStationRegion() && StationRegionReady() && !*StationRegion());
  assert(ResetStationRegion()); // Missing key is already at factory default.

  unsigned before = writes;
  webserver.args.clear(); handleStationRegion(); assert(webserver.status == 400);
  webserver.args["region"] = "bad"; handleStationRegion(); assert(webserver.status == 400);
  webserver.args["region"] = std::string(200, 'x'); handleStationRegion(); assert(webserver.status == 400);
  webserver.args["region"] = std::string(suzhou) + std::string("\0junk", 5);
  handleStationRegion(); assert(webserver.status == 400 && writes == before);
  webserver.args["region"] = shanghai;
  failSet = true; handleStationRegion(); assert(webserver.status == 503 && !*StationRegion());
  failSet = false; handleStationRegion(); assert(webserver.status == 200);
  assert(webserver.body == "{\"ok\":true,\"region\":\"[\\\"上海\\\"]\"}");
  assert(BeginStationRegion() && !strcmp(MatchStation(103700000).name, "Love Radio"));
  webserver.args["region"] = ""; handleStationRegion();
  assert(webserver.status == 200 && !*StationRegion());
  assert(!opened);
  std::cout << "PASS: station NVS persistence, failures, recovery, reset and HTTP validation\n";
}
