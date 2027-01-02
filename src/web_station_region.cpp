#include "comms.h"
#include "station_lookup.h"
#include "webremote.h"
#include <cstring>

void handleStationRegion() {
  webserver.sendHeader("Cache-Control", "no-store");
  const bool hasRegion = webserver.hasArg("region");
  const String key = webserver.arg("region");
  if (!hasRegion || key.length() >= STATION_REGION_BYTES || strlen(key.c_str()) != key.length() || StationRegionIndex(key.c_str()) < 0) {
    webserver.send(400, "application/json; charset=utf-8", "{\"ok\":false,\"error\":\"无效的台库地区\"}");
    return;
  }
  if (!SaveStationRegion(key.c_str())) {
    webserver.send(503, "application/json; charset=utf-8", "{\"ok\":false,\"error\":\"地区保存未确认，请刷新核对设备设置\"}");
    return;
  }
  String escaped;
  for (unsigned i = 0; i < key.length(); ++i) {
    if (key[i] == '"' || key[i] == '\\') escaped += '\\';
    escaped += key[i];
  }
  webserver.send(200, "application/json; charset=utf-8", "{\"ok\":true,\"region\":\"" + escaped + "\"}");
}
